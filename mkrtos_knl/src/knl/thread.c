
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
    mword_t status = mk_cpulock_lock();

    for (int i = 0; i < THREAD_ID_MAX; i++)
    {
        if (!MK_GET_BIT(g_thread_id_bitmap[i / (sizeof(umword_t) * 8)],
                        i % (sizeof(umword_t) * 8)))
        {
            MK_SET_BIT(g_thread_id_bitmap[i / (sizeof(umword_t) * 8)],
                       i % (sizeof(umword_t) * 8));
            mk_cpulock_set(status);
            return i;
        }
    }

    mk_cpulock_set(status);
    return -1;
}

void thread_id_free(int tid)
{
    if (tid < 0 || tid >= THREAD_ID_MAX)
        return;

    mword_t status = mk_cpulock_lock();
    MK_CLR_BIT(g_thread_id_bitmap[tid / (sizeof(umword_t) * 8)],
               tid % (sizeof(umword_t) * 8));
    mk_cpulock_set(status);
}

int mk_thread_assign_tid(mk_thread_t *th)
{
    if (th->tid >= 0)
        return th->tid; /* 已持有有效 TID，幂等 */

    th->tid = thread_id_alloc();
    return th->tid;
}

static bool_t thread_release(mk_kobject_t *kobj)
{
    mk_thread_t *th = container_of(kobj, mk_thread_t, kobj);
    mk_task_t *tk = th->tk;
    bool_t need_resched = FALSE;

    /* 线程退出时 wait_node 必须已被 mk_thread_force_wakeup 清理 */
    assert(mk_slist_is_empty(&th->wait_node));

    /* sleep_timer 是异步的，必须在回收时停止以防竞态 */
    mk_timer_stop(&th->sleep_timer);

    /* pthread join 通知 */
    {
        mk_semaphore_t *_sem = th->join_sem;
        if (_sem) {
            th->join_sem = NULL;
            mk_sem_post((struct mk_semaphore *)_sem);
            mk_sem_destroy((struct mk_semaphore *)_sem);
        }
    }

    if (tk)
    {
        /* 释放持有的所有 mutex，唤醒等待者 */
        need_resched = mk_mutex_cleanup_for_thread(tk, th);

        /* 从 task 的 thread_list 中移除 */
        mword_t status = mk_cpulock_lock();
        mk_task_detach_thread(tk, th);

        /* 若是 task 最后一个线程，释放 task 级资源 */
        if (mk_slist_is_empty(&tk->thread_list))
        {
            mk_cpulock_set(status);
            mk_task_release_if_last(tk);
        }
        else
        {
            mk_cpulock_set(status);
        }
    }
    else
    {
        /* 无 task 的线程（如 idle） */
        mword_t status = mk_cpulock_lock();
        mk_task_detach_thread(NULL, th);
        mk_cpulock_set(status);
    }

    /* 释放线程私有资源 */
    if (th->k_stack) {
        mk_kmem_free_align(th->k_stack);
        th->k_stack = NULL;
    }

    th->usp_bottom = NULL;
    th->usp_size = 0;
    th->usp_stack_low = NULL;
    th->usp_stack_size = 0;
    thread_id_free(th->tid);
    mk_kmem_free_align(th);

    if (tk)
        need_resched |= mk_kobject_release_dec_and_check(&tk->kobj);

    return need_resched;
}
static void thread_init_inner(mk_thread_t *th)
{
    mk_kobject_init(&th->kobj, MK_THREAD_KOBJ_TYPE);
    mk_sched_init(&th->sche);
    mk_slist_init(&th->del_node);
    mk_slist_init(&th->task_node);
    th->magic = MK_THREAD_MAGIC;
    th->status = MK_THREAD_IDLE;
    th->kobj.release = thread_release;
    mk_slist_init(&th->wait_node);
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
    th->usp_stack_low = NULL;
    th->usp_stack_size = 0;
    th->tid = -1;
    th->runtime_ns = 0;
    th->last_sched_ns = 0;
    th->sched_count = 0;
    mk_timer_init(&th->sleep_timer, NULL, NULL);
#if IS_ENABLED(CONFIG_SIGNAL)
    th->sig_mask = 0;
    th->saved_signal_psp = 0;
    th->current_signal = -1;
    memset(&th->saved_signal_ef, 0, sizeof(th->saved_signal_ef));
#endif
}
int mk_thread_init(mk_thread_t *th, int prio, int is_lock)
{
    thread_init_inner(th);
    mk_thread_set_prio(th, prio);
    if (is_lock) {
        mk_kobject_list_add(&th->kobj);
    } else {
        mk_kobject_list_add_unlock(&th->kobj);
    }
    return 0;
}

mk_thread_t *mk_thread_create_without_stack(int prio)
{

    /* 必须 8 字节对齐：PendSV 中用 LDRD 加载 sp_info_t 要求 8 字节对齐 */
    mk_thread_t *th = mk_kmem_alloc_align_named(sizeof(mk_thread_t), 8, "th. ");
    if (!th)
    {
        mk_printk("mk_thread_create failed\n");
        return NULL;
    }
    mk_thread_init(th, prio, TRUE);

    th->tid = thread_id_alloc();
    if (th->tid < 0)
    {
        mk_printk("thread_id_alloc failed\n");
        mk_kobject_list_remove(&th->kobj);
        return NULL;
    }

    return th;
}
/* 编译时校验 LDRD 对齐前提 */
_Static_assert(sizeof(sp_info_t) % 8 == 0, "sp_info_t size must be multiple of 8");
#if IS_ENABLED(CONFIG_CPU_HAS_FPU)
/* 确保 fpu_high 在 sp_info_t 中的偏移与 sched_arch.c 中硬编码的 16 一致 */
_Static_assert(__builtin_offsetof(sp_info_t, fpu_high) == 16, "fpu_high offset must be 16");
#endif

mk_thread_t *mk_thread_create(size_t stack_size, int prio)
{
    mk_thread_t *th = mk_thread_create_without_stack(prio);

    if (!th)
    {
        mk_printk("mk_thread_create failed\n");
        return NULL;
    }
    th->k_stack = mk_kmem_alloc_align_named(stack_size, 8, "kstk");
    if (!th->k_stack)
    {
        mk_printk("mk_thread_create failed\n");
        mk_kobject_list_remove(&th->kobj);
        return NULL;
    }
#if IS_ENABLED(CONFIG_THREAD_STAT)
    /* 用 0x55 填充内核栈，用于最大使用量检测 */
    memset(th->k_stack, 0x55, stack_size);
#endif
    /* 运行时验证 8 字节对齐 */
    if (((umword_t)th & 7) != 0)
        mk_printk("WARN: mk_thread_t not 8-byte aligned: %p\n", th);
    if (((umword_t)th->k_stack & 7) != 0)
        mk_printk("WARN: k_stack not 8-byte aligned: %p\n", th->k_stack);
    if (((umword_t)&th->sp & 7) != 0)
        mk_printk("WARN: sp_info not 8-byte aligned: %p\n", &th->sp);

    th->k_stack_size = stack_size;
    return th;
}

void mk_thread_run(mk_thread_t *th)
{
    bool_t ret;
    mword_t status;

    if (th->status != MK_THREAD_IDLE)
    {
        return;
    }
    status = mk_cpulock_lock();
    mk_thread_set_state(th, MK_THREAD_READY);
    ret = mk_scheduler_add(&th->sche);
    if (ret)
    {
        mk_scheduler_next();
        thread_sche_arch();
    }
    mk_cpulock_set(status);
}
mk_thread_t *mk_thread_create_run(size_t stack_size, int prio,
                            void (*entry)(void *arg), void *arg)
{
    mk_task_t *tk = mk_task_get_current();
    mk_thread_t *th = mk_thread_create(stack_size, prio);
    if (!th)
    {
        return NULL;
    }
    mk_task_attach_thread(tk, th);
    thread_knl_ef_set(th, entry, (umword_t)arg);
    mk_thread_run(th);
    return th;
}
void mk_thread_schedule(void)
{
    mword_t status;

    status = mk_cpulock_lock();
    if (mk_scheduler_next())
    {
        thread_sche_arch();
    }
    mk_cpulock_set(status);
}
void mk_thread_schedule_defer(void)
{
    mk_thread_schedule();
}
void mk_thread_suspend(void)
{
    mword_t status;

    status = mk_cpulock_lock();
    mk_thread_change_state(mk_thread_get_current(), MK_THREAD_SUSPEND, MK_THREAD_READY);
    mk_scheduler_del(&mk_thread_get_current()->sche);
    mk_thread_schedule();
    mk_cpulock_set(status);
}
int thread_change_prio_self(int new_prio)
{
    return mk_thread_change_prio(mk_thread_get_current(), new_prio);
}
int mk_thread_change_prio(mk_thread_t *th, int new_prio)
{
    int old_prio;
    mword_t status;
    bool_t is_run = FALSE;

    status = mk_cpulock_lock();
    old_prio = mk_thread_get_prio(th);
    if (!(mk_thread_get_status(th) & MK_THREAD_SUSPEND))
    {
        mk_thread_change_state(th, MK_THREAD_SUSPEND, MK_THREAD_READY);
        mk_scheduler_del(&th->sche);
        is_run = TRUE;
    }
    mk_thread_set_prio(th, new_prio);
    if (is_run)
    {
        mk_thread_change_state(th, MK_THREAD_READY, MK_THREAD_SUSPEND);
        if (mk_scheduler_add(&th->sche))
        {
            mk_thread_schedule();
        }
    }
    mk_cpulock_set(status);
    return 0;
}
mk_thread_t *mk_thread_get_current(void)
{
    mk_scheduler_t *sc;

    sc = mk_scheduler_get_current();

    return sc->cur_sche ? container_of(sc->cur_sche, mk_thread_t, sche) : NULL;
}

/**
 * @brief 通过 TID 查找线程的回调上下文
 */
struct find_tid_ctx {
    int tid;
    mk_thread_t *result;
};

static bool_t thread_find_by_tid_cb(mk_kobject_t *kobj, void *arg)
{
    struct find_tid_ctx *ctx = (struct find_tid_ctx *)arg;
    mk_thread_t *th = container_of(kobj, mk_thread_t, kobj);
    if (th->tid == ctx->tid)
    {
        /* kobject_foreach 锁保护下递增引用，无竞争窗口 */
        mk_kobject_ref_inc(&th->kobj);
        ctx->result = th;
        return FALSE;
    }
    return TRUE;
}

/**
 * @brief 通过全局 TID 查找线程（返回已持有引用的指针）
 *
 * 调用者使用完毕后必须调用 mk_kobject_release_dec_and_check(&th->kobj)。
 * 若需在持有引用期间阻塞（如 pthread_join），应先释放引用再阻塞。
 *
 * @param tid 线程 ID
 * @return 找到返回 mk_thread_t*（已引用），未找到返回 NULL
 */
mk_thread_t *mk_thread_find_by_tid(int tid)
{
    struct find_tid_ctx ctx = { .tid = tid, .result = NULL };
    mk_kobject_foreach(MK_THREAD_KOBJ_TYPE, thread_find_by_tid_cb, &ctx);
    return ctx.result;
}

/* ================================================================
 * 线程延迟回调
 * ================================================================ */

/**
 * @brief 设置线程延迟回调（原子写，cpulock 保护）
 */
void mk_thread_deferred_cb_set(mk_thread_t *target, mk_thread_deferred_cb_t cb)
{
    mword_t status = mk_cpulock_lock();
    target->deferred_cb = cb;
    _dmb(ish);
    mk_cpulock_set(status);
}

/**
 * @brief 延迟回调：调用 thread_exit_arch 退出当前线程
 */
static void thread_terminate_cb(mk_thread_t *th)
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
void mk_thread_delete(mk_thread_t *target)
{
    assert(target != NULL);

    mk_thread_t *self = mk_thread_get_current();

    if (target == self)
    {
        thread_exit_arch();
        __builtin_unreachable();
    }

    /* 删除其他线程 */
    mword_t status = mk_cpulock_lock();

    target->deferred_cb = thread_terminate_cb;
    _dmb(ish);

    if (mk_thread_get_status(target) & MK_THREAD_SUSPEND)
        mk_thread_force_wakeup(target);

    mk_cpulock_set(status);
}

#if IS_ENABLED(CONFIG_THREAD_STAT)

static bool_t thread_foreach_cb(mk_kobject_t *kobj, void *arg)
{
    struct {
        bool_t (*cb)(mk_thread_t *, void *);
        void *arg;
    } *ctx = (void *)arg;

    mk_thread_t *th = container_of(kobj, mk_thread_t, kobj);
    return ctx->cb(th, ctx->arg);
}

void mk_thread_foreach(bool_t (*cb)(mk_thread_t *, void *), void *arg)
{
    struct {
        bool_t (*cb)(mk_thread_t *, void *);
        void *arg;
    } ctx = { cb, arg };

    mk_kobject_foreach(MK_THREAD_KOBJ_TYPE, thread_foreach_cb, &ctx);
}

void mk_thread_stack_fill(mk_thread_t *th)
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
size_t mk_thread_stack_max_usage(mk_thread_t *th)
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

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_thread_create);
MK_EXPORT_SYMBOL(mk_thread_create_run);
MK_EXPORT_SYMBOL(mk_thread_run);
MK_EXPORT_SYMBOL(mk_thread_get_current);
MK_EXPORT_SYMBOL(mk_thread_schedule);
MK_EXPORT_SYMBOL(mk_thread_schedule_defer);
MK_EXPORT_SYMBOL(mk_thread_suspend);
MK_EXPORT_SYMBOL(mk_thread_change_prio);
MK_EXPORT_SYMBOL(mk_thread_delete);
