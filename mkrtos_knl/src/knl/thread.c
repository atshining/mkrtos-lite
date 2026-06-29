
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
#include <semaphore.h>
#include <wait.h>
#include <cpulock.h>
#include <mpu_mem.h>

/* ================================================================
 * 全局线程 ID 位图分配器
 * ================================================================ */

#define THREAD_ID_MAX 128
static umword_t g_thread_id_bitmap[ROUND_UP(THREAD_ID_MAX, sizeof(umword_t) * 8)];

static int thread_id_alloc(void)
{
    mword_t status = cpulock_lock();

    for (int i = 0; i < THREAD_ID_MAX; i++)
    {
        if (!MK_GET_BIT(g_thread_id_bitmap[i / (sizeof(umword_t) * 8)],
                        i % (sizeof(umword_t) * 8)))
        {
            MK_SET_BIT(g_thread_id_bitmap[i / (sizeof(umword_t) * 8)],
                       i % (sizeof(umword_t) * 8));
            cpulock_set(status);
            return i;
        }
    }

    cpulock_set(status);
    return -1;
}

static void thread_id_free(int tid)
{
    if (tid < 0 || tid >= THREAD_ID_MAX)
        return;

    mword_t status = cpulock_lock();
    MK_CLR_BIT(g_thread_id_bitmap[tid / (sizeof(umword_t) * 8)],
               tid % (sizeof(umword_t) * 8));
    cpulock_set(status);
}

int thread_assign_tid(thread_t *th)
{
    if (th->tid >= 0)
        return th->tid; /* 已持有有效 TID，幂等 */

    th->tid = thread_id_alloc();
    return th->tid;
}

static bool_t thread_release(kobject_t *kobj)
{
    thread_t *th = container_of(kobj, thread_t, kobj);
    task_t *tk = th->tk;
    bool_t need_resched = FALSE;

    /* 线程退出时 wait_node 必须已被 thread_force_wakeup 清理 */
    assert(slist_is_empty(&th->wait_node));

    /* sleep_timer 是异步的，必须在回收时停止以防竞态 */
    timer_stop(&th->sleep_timer);

    /* pthread join 通知 */
    {
        semaphore_t *_sem = th->join_sem;
        if (_sem) {
            th->join_sem = NULL;
            sem_post((struct semaphore *)_sem);
            sem_destroy((struct semaphore *)_sem);
        }
    }

    if (tk)
    {
        /* 释放持有的所有 mutex，唤醒等待者 */
        need_resched = mutex_cleanup_for_thread(tk, th);

        /* 从 task 的 thread_list 中移除 */
        mword_t status = cpulock_lock();
        task_detach_thread(tk, th);

        /* 若是 task 最后一个线程，释放 task 级资源 */
        if (slist_is_empty(&tk->thread_list))
        {
            cpulock_set(status);
            task_release_if_last(tk);
        }
        else
        {
            cpulock_set(status);
        }
    }
    else
    {
        /* 无 task 的线程（如 idle） */
        mword_t status = cpulock_lock();
        task_detach_thread(NULL, th);
        cpulock_set(status);
    }

    /* 释放线程私有资源 */
    if (th->k_stack) {
        kmem_free_align(th->k_stack);
        th->k_stack = NULL;
    }

    th->usp_bottom = NULL;
    th->usp_size = 0;
    thread_id_free(th->tid);
    kmem_free_align(th);

    if (tk)
        need_resched |= kobject_release_dec_and_check(&tk->kobj);

    return need_resched;
}
static void thread_init_inner(thread_t *th)
{
    kobject_init(&th->kobj, THREAD_KOBJ_TYPE);
    sched_init(&th->sche);
    slist_init(&th->del_node);
    th->magic = THREAD_MAGIC;
    th->status = THREAD_IDLE;
    th->kobj.release = thread_release;
    slist_init(&th->wait_node);
    th->original_prio = th->sche.prio;
    th->blocking_wq = NULL;
    th->tk = NULL;
    th->deferred_cb = NULL;
    th->in_syscall = 0;
    th->pthread_ptr = NULL;
    th->join_sem = NULL;
    th->detachstate = 0;
    th->cancel_requested = 0;
    th->k_stack = NULL;
    th->k_stack_size = 0;
    th->usp_bottom = NULL;
    th->usp_size = 0;
    th->tid = -1;
    th->runtime_ns = 0;
    th->last_sched_ns = 0;
    th->sched_count = 0;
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

    th->tid = thread_id_alloc();
    if (th->tid < 0)
    {
        printk("thread_id_alloc failed\n");
        kobject_list_remove(&th->kobj);
        return NULL;
    }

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
#if IS_ENABLED(CONFIG_THREAD_STAT)
    /* 用 0x55 填充内核栈，用于最大使用量检测 */
    memset(th->k_stack, 0x55, stack_size);
#endif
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

/**
 * @brief 通过 TID 查找线程的回调上下文
 */
struct find_tid_ctx {
    int tid;
    thread_t *result;
};

static bool_t thread_find_by_tid_cb(kobject_t *kobj, void *arg)
{
    struct find_tid_ctx *ctx = (struct find_tid_ctx *)arg;
    thread_t *th = container_of(kobj, thread_t, kobj);
    if (th->tid == ctx->tid)
    {
        ctx->result = th;
        return FALSE; /* 找到，终止遍历 */
    }
    return TRUE; /* 继续 */
}

/**
 * @brief 通过全局 TID 查找线程
 *
 * 遍历 kobject_foreach(THREAD_KOBJ_TYPE) 查找匹配 tid。
 * 内部持锁，返回的指针在调用者释放锁后可能失效。
 *
 * @param tid 线程 ID
 * @return 找到返回 thread_t*，未找到返回 NULL
 */
thread_t *thread_find_by_tid(int tid)
{
    struct find_tid_ctx ctx = { .tid = tid, .result = NULL };
    kobject_foreach(THREAD_KOBJ_TYPE, thread_find_by_tid_cb, &ctx);
    return ctx.result;
}

/* ================================================================
 * 线程延迟回调
 * ================================================================ */

/**
 * @brief 设置线程延迟回调（原子写，cpulock 保护）
 */
void thread_deferred_cb_set(thread_t *target, thread_deferred_cb_t cb)
{
    mword_t status = cpulock_lock();
    target->deferred_cb = cb;
    _dmb(ish);
    cpulock_set(status);
}

/**
 * @brief 延迟回调：调用 thread_exit_arch 退出当前线程
 */
static void thread_terminate_cb(thread_t *th)
{
    (void)th;
    thread_exit_arch();
    __builtin_unreachable();
}


/**
 * @brief 删除任意线程（包括自身）
 *
 * - 目标为自身：设置 deferred_cb 后让出 CPU，下次被调度时在安全点
 *   （PendSV 重定向或 syscall 返回）执行 thread_exit_arch 退出。
 * - 目标为其他线程：设置 deferred_cb；若目标阻塞中则强制唤醒。
 */
void thread_delete(thread_t *target)
{
    assert(target != NULL);

    thread_t *self = thread_get_current();

    if (target == self)
    {
        thread_exit_arch();
        __builtin_unreachable();
    }

    /* 删除其他线程 */
    mword_t status = cpulock_lock();

    target->deferred_cb = thread_terminate_cb;
    _dmb(ish);

    if (thread_get_status(target) & THREAD_SUSPEND)
        thread_force_wakeup(target);

    cpulock_set(status);
}

#if IS_ENABLED(CONFIG_THREAD_STAT)

static bool_t thread_foreach_cb(kobject_t *kobj, void *arg)
{
    struct {
        bool_t (*cb)(thread_t *, void *);
        void *arg;
    } *ctx = (void *)arg;

    thread_t *th = container_of(kobj, thread_t, kobj);
    return ctx->cb(th, ctx->arg);
}

void thread_foreach(bool_t (*cb)(thread_t *, void *), void *arg)
{
    struct {
        bool_t (*cb)(thread_t *, void *);
        void *arg;
    } ctx = { cb, arg };

    kobject_foreach(THREAD_KOBJ_TYPE, thread_foreach_cb, &ctx);
}

void thread_stack_fill(thread_t *th)
{
    if (th->k_stack && th->k_stack_size > 0)
        memset(th->k_stack, 0x55, th->k_stack_size);
}

/**
 * @brief 获取内核栈最大使用量（字节）
 *
 * 栈自高地址向低地址增长。从栈底（最低地址）向上扫描，
 * 找到第一个非 0x55 字节即停止 — 该位置以上的字节已被使用过。
 */
size_t thread_stack_max_usage(thread_t *th)
{
    uint8_t *stack;
    size_t i;

    if (!th->k_stack || th->k_stack_size == 0)
        return 0;

    stack = (uint8_t *)th->k_stack;

    for (i = 0; i < th->k_stack_size; i++)
    {
        if (stack[i] != 0x55)
        {
            /* 栈底[i]被写过 → 从 i 到栈顶都被使用过 */
            return th->k_stack_size - i;
        }
    }
    return 0; /* 栈从未被使用过 */
}

#endif /* CONFIG_THREAD_STAT */
