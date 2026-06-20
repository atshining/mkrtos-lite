
#include <types.h>
#include <scheduler.h>
#include <ref.h>
#include <arch.h>
#include <kmem.h>
#include <string.h>
#include <thread.h>
#include <task.h>
#include <scheduler.h>
#include <asm/thread_arch.h>
#include <task.h>
#include <auto_call.h>
#include <mutex.h>
#include <wait.h>
#include <cpulock.h>

static void thread_release(kobject_t *kobj)
{
    thread_t *th = container_of(kobj, thread_t, kobj);
    task_t *tk = th->tk;

    /*
     * 线程销毁时可能仍在 mutex wait_list 或 wait_queue wait_list
     * 中。无条件摘除 + 停定时器：slist_del 对自循环节点为 no-op，
     * timer_stop 对已停止定时器为 no-op。
     */
    {
        mword_t status = cpulock_lock();
        slist_del(&th->wait_node);
        slist_init(&th->wait_node);
        slist_del(&th->kobj.task_node);
        slist_init(&th->kobj.task_node);
        th->blocking_wq = NULL;
        timer_stop(&th->sleep_timer);
        cpulock_set(status);
    }
    if (th->k_stack)
    {
        kmem_free_align(th->k_stack);
    }

    /*
     * 释放用户态 RAM（由 mpu_mem_alloc 通过 kmem_alloc_align 分配）。
     * 对应的 MPU region slot 由 task_release 统一清理。
     */
    if (th->usp_bottom)
    {
        kmem_free_align(th->usp_bottom);
        th->usp_bottom = NULL;
        th->usp_size = 0;
    }

    kmem_free_align(th);

    /*
     * 递减所属 task 的引用计数，反转 task_attach_thread 中的
     * kobject_ref_inc。若 task 引用计数归零则触发 task_release。
     * 必须在释放 th 之后执行，避免 use-after-free。
     */
    if (tk)
    {
        kobject_release_dec_and_check(&tk->kobj);
    }
}
static void thread_init_inner(thread_t *th)
{
    kobject_init(&th->kobj, THREAD_KOBJ_TYPE);
    sched_init(&th->sche);
    slist_init(&th->del_node);
    th->magic = THREAD_MAGIC;
    th->status = THREAD_IDLE;
    th->kobj.release = thread_release;
    slist_init(&th->timeout_node);
    th->wakeup_tick = 0;
    slist_init(&th->wait_node);
    th->original_prio = th->sche.prio;
    th->blocking_wq = NULL;
    th->tk = NULL;
    th->k_stack = NULL;
    th->k_stack_size = 0;
    th->usp_bottom = NULL;
    th->usp_size = 0;
    timer_init(&th->sleep_timer, NULL, NULL);
}
int thread_init(thread_t *th, int prio, int is_lock)
{
    thread_init_inner(th);
    thread_set_prio(th, prio);
    if (is_lock) {
        kobject_list_add(&th->kobj);
    } else {
        kobject_list_add_unlock(&th->kobj);
    }
    return 0;
}
thread_t *thread_create_without_stack(int prio)
{
    /* 必须 8 字节对齐：PendSV 中用 LDRD 加载 sp_info_t 要求 8 字节对齐 */
    thread_t *th = kmem_alloc_align(sizeof(thread_t), 8);
    if (!th)
    {
        printk("thread_create failed\n");
        return NULL;
    }
    thread_init(th, prio, TRUE);
    return th;
}
/* 编译时校验 LDRD 对齐前提 */
_Static_assert(sizeof(sp_info_t) % 8 == 0, "sp_info_t size must be multiple of 8");

thread_t *thread_create(size_t stack_size, int prio)
{
    thread_t *th = thread_create_without_stack(prio);

    if (!th)
    {
        printk("thread_create failed\n");
        return NULL;
    }
    th->k_stack = kmem_alloc_align(stack_size, 8);
    if (!th->k_stack)
    {
        printk("thread_create failed\n");
        kobject_list_remove(&th->kobj);
        return NULL;
    }
    /* 运行时验证 8 字节对齐 */
    if (((umword_t)th & 7) != 0)
        printk("WARN: thread_t not 8-byte aligned: %p\n", th);
    if (((umword_t)th->k_stack & 7) != 0)
        printk("WARN: k_stack not 8-byte aligned: %p\n", th->k_stack);
    if (((umword_t)&th->sp & 7) != 0)
        printk("WARN: sp_info not 8-byte aligned: %p\n", &th->sp);

    th->k_stack_size = stack_size;
    return th;
}

void thread_run(thread_t *th)
{
    bool_t ret;
    mword_t status;

    if (th->status != THREAD_IDLE)
    {
        return;
    }
    status = cpulock_lock();
    thread_set_state(th, THREAD_READY);
    ret = scheduler_add(&th->sche);
    if (ret)
    {
        scheduler_next();
        thread_sche_arch();
    }
    cpulock_set(status);
}
thread_t *thread_create_run(size_t stack_size, int prio,
                            void (*entry)(void *arg), void *arg)
{
    task_t *tk = task_get_current();
    thread_t *th = thread_create(stack_size, prio);
    if (!th)
    {
        return NULL;
    }
    task_attach_thread(tk, th);
    thread_knl_ef_set(th, entry, (umword_t)arg);
    thread_run(th);
    return th;
}
void thread_schedule(void)
{
    mword_t status;

    status = cpulock_lock();
    if (scheduler_next())
    {
        thread_sche_arch();
    }
    cpulock_set(status);
}
void thread_schedule_defer(void)
{
    thread_schedule();
}
void thread_suspend(void)
{
    mword_t status;

    status = cpulock_lock();
    thread_change_state(thread_get_current(), THREAD_SUSPEND, THREAD_READY);
    scheduler_del(&thread_get_current()->sche);
    thread_schedule();
    cpulock_set(status);
}
int thread_change_prio_self(int new_prio)
{
    return thread_change_prio(thread_get_current(), new_prio);
}
int thread_change_prio(thread_t *th, int new_prio)
{
    int old_prio;
    mword_t status;
    bool_t is_run = FALSE;

    status = cpulock_lock();
    old_prio = thread_get_prio(th);
    if (!(thread_get_status(th) & THREAD_SUSPEND))
    {
        thread_change_state(th, THREAD_SUSPEND, THREAD_READY);
        scheduler_del(&th->sche);
        is_run = TRUE;
    }
    thread_set_prio(th, new_prio);
    if (is_run)
    {
        thread_change_state(th, THREAD_READY, THREAD_SUSPEND);
        if (scheduler_add(&th->sche))
        {
            thread_schedule();
        }
    }
    cpulock_set(status);
    return 0;
}
thread_t *thread_get_current(void)
{
    scheduler_t *sc;

    sc = scheduler_get_current();

    return sc->cur_sche ? container_of(sc->cur_sche, thread_t, sche) : NULL;
}

/* ================================================================
 * 超时基础设施
 * ================================================================ */

static slist_head_t timeout_list;

void thread_timeout_init(void)
{
    slist_init(&timeout_list);
}
INIT_KOBJ(thread_timeout_init);

/**
 * @brief 将线程加入超时链表（按唤醒 tick 升序排列）
 */
void thread_timeout_add(thread_t *th, umword_t timeout_ticks)
{
    thread_t *entry;

    th->wakeup_tick = sys_tick_cnt_get() + timeout_ticks;

    /* 按 wakeup_tick 升序插入 */
    slist_foreach(entry, &timeout_list, timeout_node)
    {
        if (th->wakeup_tick < entry->wakeup_tick)
        {
            /* 插入到 entry 之前 */
            slist_add(entry->timeout_node.prev, &th->timeout_node);
            systick_reprogram();
            return;
        }
    }
    /* 未找到更大的，追加到末尾 */
    slist_add_append(&timeout_list, &th->timeout_node);
    systick_reprogram();
}

/**
 * @brief 将线程从超时链表中移除
 */
void thread_timeout_del(thread_t *th)
{
    if (th->wakeup_tick != 0)
    {
        slist_del(&th->timeout_node);
        slist_init(&th->timeout_node);
        th->wakeup_tick = 0;
    }
}

/**
 * @brief 检查并处理所有已超时的线程（由 SysTick 调用）
 */
bool_t thread_timeout_check(void)
{
    thread_t *th;
    mword_t status;
    umword_t now;
    bool_t need_resched = FALSE;
    thread_t *cur;

    status = cpulock_lock();
    now = sys_tick_cnt_get();
    cur = thread_get_current();

    while (!slist_is_empty(&timeout_list))
    {
        th = container_of(slist_first(&timeout_list), thread_t, timeout_node);

        if ((mword_t)(th->wakeup_tick - now) > 0)
        {
            /* 链表有序，后续也都未超时 */
            break;
        }

        /* 从超时链表移除 */
        slist_del(&th->timeout_node);
        slist_init(&th->timeout_node);
        th->wakeup_tick = 0;

        /* 从互斥锁/等待队列中移除（slist_del 对自循环节点无操作） */
        slist_del(&th->wait_node);
        slist_init(&th->wait_node);
        th->blocking_wq = NULL;

        /* 将线程加入就绪队列 */
        thread_set_state(th, THREAD_READY);
        scheduler_add(&th->sche);

        if (cur && thread_get_prio(th) > thread_get_prio(cur))
        {
            need_resched |= TRUE;
        }
    }

    cpulock_set(status);

    return need_resched;
}

/**
 * @brief 获取最早超时的 wakeup_tick 值
 *
 * 超时链表按 wakeup_tick 升序排列，第一个节点即为最早的超时。
 * 用于 nohz 计算下一个定时器到期时间。
 *
 * @return 最早的绝对 wakeup_tick，无超时则返回 0
 */
umword_t thread_timeout_next_tick(void)
{
    if (slist_is_empty(&timeout_list))
    {
        return 0;
    }
    thread_t *first = container_of(slist_first(&timeout_list),
                                   thread_t, timeout_node);
    return first->wakeup_tick;
}
