/**
 * @file condvar.c
 * @author ATShining (1358745329@qq.com)
 * @brief 条件变量实现 — Mesa 语义，支持超时等待和 ISR 安全唤醒
 * @version 0.1
 * @date 2026-06-26
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <condvar.h>
#include <mutex.h>
#include <sync_name.h>
#include <thread.h>
#include <scheduler.h>
#include <cpulock.h>
#include <arch.h>
#include <kmem.h>
#include <err.h>
#include <printk.h>
#include <wait.h>
#include <time.h>

/* ================================================================
 * 内部辅助
 * ================================================================ */

/**
 * @brief 判断线程的 wait_node 是否已从等待队列中移除
 *
 * __thread_wakeup_common 会调用 mk_slist_del 将节点摘除，使节点自循环
 * （next 指向自身）。此谓词在线程被唤醒后在 cpulock 内使用，
 * 区分"仍在等待队列中"和"已被 signal/broadcast 移除"两种状态。
 */
static inline bool_t is_wait_node_removed(mk_thread_t *th)
{
    return th->wait_node.next == &th->wait_node;
}

/* ================================================================
 * 公共 API
 * ================================================================ */

/**
 * @brief 初始化静态分配的条件变量
 */
void mk_condvar_init(mk_condvar_t *cv)
{
    mk_kobject_init(&cv->kobj, MK_CONDVAR_KOBJ_TYPE);
    mk_slist_init(&cv->wait_list);
    mk_kobject_set_name(&cv->kobj, "cv");
}

/**
 * @brief 动态创建条件变量
 */
static bool_t condvar_release(mk_kobject_t *kobj)
{
    mk_condvar_t *cv = container_of(kobj, mk_condvar_t, kobj);
    mk_kmem_free(cv);
    return FALSE;
}

mk_condvar_t *mk_condvar_create(void)
{
    mk_condvar_t *cv = mk_kmem_alloc_named(sizeof(mk_condvar_t), "cv ");
    if (!cv)
    {
        return NULL;
    }
    mk_condvar_init(cv);
    cv->kobj.release = condvar_release;
    mk_kobject_list_add(&cv->kobj);
    return cv;
}

/**
 * @brief 创建/打开命名条件变量（跨进程共享）
 */
mk_condvar_t *mk_condvar_create_named(const char *name, bool_t *existed)
{
    mk_kobject_t *existing;
    mk_condvar_t *cv;

    if (!name)
        return NULL;

    /* 若同名 condvar 已存在，直接返回 */
    existing = mk_sync_name_lookup(name, MK_CONDVAR_KOBJ_TYPE);
    if (existing)
    {
        if (existed)
            *existed = TRUE;
        return container_of(existing, mk_condvar_t, kobj);
    }

    /* 创建新 condvar */
    cv = mk_condvar_create();
    if (!cv)
        return NULL;

    /* 注册名称 → kobject 映射 */
    if (mk_sync_name_register(name, &cv->kobj, MK_CONDVAR_KOBJ_TYPE) < 0)
    {
        /* 注册失败：销毁对象 */
        mk_kobject_list_remove(&cv->kobj);
        return NULL;
    }

    if (existed)
        *existed = FALSE;
    return cv;
}

/**
 * @brief 条件变量等待的内部实现
 *
 * 遵循 Mesa 语义：
 * 1. 验证当前线程持有 mutex
 * 2. 释放 mutex
 * 3. 将当前线程加入 cv 的优先级等待队列
 * 4. 阻塞等待直到被唤醒或超时
 * 5. 被唤醒后重新获取 mutex
 *
 * @param cv         条件变量
 * @param mtx        互斥锁（当前线程必须已持有）
 * @param timeout_ns 超时纳秒数。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EPERM 未持有 mutex，
 *         -EIDRM 已销毁，-EINTR 信号唤醒，-ECANCELED 强制唤醒
 */
static int condvar_wait_inner(mk_condvar_t *cv, mk_mutex_t *mtx, uint64_t timeout_ns)
{
    mk_thread_t *cur = mk_thread_get_current();
    mword_t status;
    int64_t ret;
    int result;

    /* 验证当前线程持有 mutex */
    if (mtx->holder != cur)
        return -EPERM;

    /*
     * 零超时快速路径：timeout_ns == 0 表示不等待，释放 mutex 后
     * 立即重获取并返回 -ETIMEDOUT。
     *
     * 虽然线程不阻塞，但在 mk_mutex_unlock 和 mk_mutex_lock 之间
     * 另一个线程可能调用 mk_condvar_destroy。为防止 cv 内存被释放，
     * 仍需增加引用计数保护。
     */
    if (timeout_ns == 0)
    {
        mk_kobject_ref_inc(&cv->kobj);
        if (cv->kobj.kobj_type != MK_CONDVAR_KOBJ_TYPE)
        {
            mk_kobject_release_dec_and_check(&cv->kobj);
            return -EIDRM;
        }
        mk_mutex_unlock(mtx);
        mk_mutex_lock(mtx);
        mk_kobject_release_dec_and_check(&cv->kobj);
        return -ETIMEDOUT;
    }

    /*
     * 增加 cv 的引用计数，防止在 wait 期间被 mk_condvar_destroy 释放内存。
     * mk_ref_counter_inc 基于 mk_atomic_inc，无需 cpulock 保护。
     * 返回前通过 mk_kobject_release_dec_and_check 释放引用。
     */
    mk_kobject_ref_inc(&cv->kobj);

    /*
     * 关键顺序：
     * 1. cpulock 保护下将当前线程加入 wait_list
     * 2. 释放 cpulock 和 mutex
     *
     * 若先释放 mutex 再加入 wait_list，signal 可能在间隙中丢失
     * （classic lost wakeup）：signal 检查 wait_list 时线程尚未加入，
     * 唤醒无人，随后线程加入等待并永久休眠。
     */
    status = mk_cpulock_lock();

    /*
     * 检查条件变量是否在加锁期间已被销毁。
     * 此时 mutex 仍由当前线程持有（尚未调用 mk_mutex_unlock），
     * 保持锁状态不变直接返回，由调用者负责解锁。
     */
    if (cv->kobj.kobj_type != MK_CONDVAR_KOBJ_TYPE)
    {
        mk_cpulock_set(status);
        result = -EIDRM;
        goto out_release;
    }

    /* 将当前线程加入优先级等待队列（在 cpulock 保护下，signal 可见） */
    mk_wait_add_waiter_prio(&cv->wait_list, cur);

    /* 释放 cpulock，使 signal/broadcast 可以进入临界区 */
    mk_cpulock_set(status);

    /*
     * 释放 mutex。
     * 此时线程已在 wait_list 中，若 mk_mutex_unlock 触发调度或期间
     * 有 signal 到达，signal 能在 wait_list 中找到本线程并正确唤醒。
     * mk_mutex_unlock 必须在 cpulock 外调用（内部可能 mk_thread_schedule）。
     */
    mk_mutex_unlock(mtx);

    /*
     * 重新获取 cpulock，检查在 mk_mutex_unlock 期间是否已有 signal 到达。
     * signal 通过 __thread_wakeup_common 唤醒时会调用 mk_slist_del 将
     * wait_node 从链表摘除（变为自循环）。若 wait_node 已自循环，
     * 说明已被提前唤醒，无需再阻塞。
     */
    status = mk_cpulock_lock();

    /*
     * 再次检查 cv 是否在 mk_mutex_unlock 期间被 destroy。
     * mk_condvar_destroy 会设置 kobj_type = MK_BASE_KOBJ_TYPE 并唤醒所有等待者。
     */
    if (cv->kobj.kobj_type != MK_CONDVAR_KOBJ_TYPE)
    {
        /* destroy 已通过 mk_wait_wake_highest_prio 将我们移出 wait_list */
        mk_slist_del(&cur->wait_node);   /* no-op 若已自循环 */
        mk_slist_init(&cur->wait_node);
        mk_cpulock_set(status);
        mk_mutex_lock(mtx);
        result = -EIDRM;
        goto out_release;
    }

    /*
     * 检查是否在 mk_mutex_unlock 期间已被 signal/broadcast 唤醒。
     * wait_node 自循环 = 已被 __thread_wakeup_common 从 wait_list 移除。
     */
    if (is_wait_node_removed(cur))
    {
        /*
         * 已被唤醒：跳过阻塞，直接进入唤醒后处理。
         *
         * 需检查 kobj_type 以区分 signal 唤醒与 destroy 强制摘除。
         * mk_condvar_destroy 对未挂起线程会手动摘除 wait_node 并
         * 将 kobj_type 设为 MK_BASE_KOBJ_TYPE，此处检测该哨兵。
         */
        mk_cpulock_set(status);
        mk_mutex_lock(mtx);
        if (cv->kobj.kobj_type != MK_CONDVAR_KOBJ_TYPE)
            result = -EIDRM;
        else
            result = 0;
        goto out_release;
    }

    /* 未被提前唤醒：阻塞等待 signal/broadcast 或超时 */
    ret = mk_schedule_timeout_ns(timeout_ns);

    /* ================================================================
     * 被唤醒后处理
     *
     * mk_schedule_timeout_ns 返回时已重新持有 cpulock，
     * 可以安全地检查 wait_node 状态判断唤醒原因。
     * ================================================================ */

    if (ret < 0)
    {
        /*
         * 异常唤醒路径：
         * - force_wakeup + kobj_type 哨兵 → -EIDRM（销毁唤醒）
         * - force_wakeup 无哨兵          → -ECANCELED（线程退出等）
         * - signal_wakeup               → -EINTR
         *
         * 与 rwlock/semaphore 保持一致：检测哨兵以区分销毁唤醒。
         */
        mk_slist_del(&cur->wait_node);   /* no-op 若已自循环 */
        mk_slist_init(&cur->wait_node);

        mk_cpulock_set(status);
        mk_mutex_lock(mtx);
        if (cv->kobj.kobj_type != MK_CONDVAR_KOBJ_TYPE)
            result = -EIDRM;
        else
            result = (int)ret;
        goto out_release;
    }

    if (ret == 0)
    {
        /*
         * 超时唤醒：mk_schedule_timeout_ns 返回 0 表示超时到期。
         *
         * wait_node 已被 timeout_wake_cb → __thread_wakeup_common
         * 从 wait_list 移除并自循环，mk_slist_del / mk_slist_init
         * 在此为防御性 no-op（处理未来可能更改的唤醒路径）。
         *
         * 必须检查 kobj_type 哨兵，因为超时到期与 destroy 之间
         * 可能存在窗口：thread 被定时器唤醒、加入就绪队列后，
         * destroy 可在 thread 被调度前发生。
         */
        mk_slist_del(&cur->wait_node);
        mk_slist_init(&cur->wait_node);

        /*
         * 在开中断重获取 mutex 前检查 destroy 哨兵。
         * 若 mk_condvar_destroy 已设置 kobj_type = MK_BASE_KOBJ_TYPE，
         * 返回 -EIDRM 而非 -ETIMEDOUT，保持与 broadcast/signal
         * 唤醒路径一致的 destroy 检测语义。
         */
        if (cv->kobj.kobj_type != MK_CONDVAR_KOBJ_TYPE)
        {
            mk_cpulock_set(status);
            mk_mutex_lock(mtx);
            result = -EIDRM;
            goto out_release;
        }

        mk_cpulock_set(status);
        mk_mutex_lock(mtx);
        result = -ETIMEDOUT;
        goto out_release;
    }

    /*
     * ret > 0：被 signal/broadcast 正常唤醒。
     * wait_node 已被 __thread_wakeup_common 从 wait_list 移除并自循环。
     */
    mk_slist_init(&cur->wait_node);

    /*
     * 检查条件变量是否在等待期间被销毁（destroy 哨兵）。
     * 由于持有引用计数，cv 内存仍然有效。
     */
    if (cv->kobj.kobj_type != MK_CONDVAR_KOBJ_TYPE)
    {
        mk_cpulock_set(status);
        mk_mutex_lock(mtx);
        result = -EIDRM;
        goto out_release;
    }

    mk_cpulock_set(status);
    mk_mutex_lock(mtx);
    result = 0;

out_release:
    mk_kobject_release_dec_and_check(&cv->kobj);
    return result;
}

/**
 * @brief 等待条件变量（永久等待）
 */
int mk_condvar_wait(mk_condvar_t *cv, mk_mutex_t *mtx)
{
    return condvar_wait_inner(cv, mtx, MK_WAIT_FOREVER_NS);
}

/**
 * @brief 等待条件变量，带毫秒超时
 */
int mk_condvar_wait_timeout(mk_condvar_t *cv, mk_mutex_t *mtx, umword_t timeout_ms)
{
    if (timeout_ms == MK_WAIT_FOREVER)
        return condvar_wait_inner(cv, mtx, MK_WAIT_FOREVER_NS);
    return condvar_wait_inner(cv, mtx, MK_MS_TO_NS(timeout_ms));
}

/**
 * @brief 等待条件变量，带纳秒超时
 */
int mk_condvar_wait_timeout_ns(mk_condvar_t *cv, mk_mutex_t *mtx, uint64_t timeout_ns)
{
    return condvar_wait_inner(cv, mtx, timeout_ns);
}

/**
 * @brief 唤醒内部实现 — 公共逻辑
 *
 * 完成等待者唤醒，通过 @p need_resched 返回是否需要调度。
 * 调用者负责根据上下文选择 mk_thread_schedule() 或 mk_thread_schedule_defer()。
 *
 * @param cv          条件变量
 * @param wake_all    TRUE=唤醒全部 (broadcast), FALSE=唤醒一个 (signal)
 * @param need_resched 输出：是否需要上下文切换
 * @return 0 成功（包括无等待者的 no-op 情况）
 */
static int condvar_signal_inner(mk_condvar_t *cv, bool_t wake_all,
                                 bool_t *need_resched)
{
    mword_t status;

    *need_resched = FALSE;
    status = mk_cpulock_lock();

    if (mk_slist_is_empty(&cv->wait_list))
    {
        mk_cpulock_set(status);
        return 0;
    }

    if (wake_all)
    {
        /* broadcast: 唤醒所有等待者 */
        while (!mk_slist_is_empty(&cv->wait_list))
        {
            bool_t resched_one;
            mk_wait_wake_highest_prio(&cv->wait_list, &resched_one);
            if (resched_one)
                *need_resched = TRUE;
        }
    }
    else
    {
        /* signal: 唤醒最高优先级等待者 */
        mk_wait_wake_highest_prio(&cv->wait_list, need_resched);
    }

    mk_cpulock_set(status);
    return 0;
}

/**
 * @brief 唤醒等待队列中最高优先级的线程（线程上下文）
 */
int mk_condvar_signal(mk_condvar_t *cv)
{
    bool_t need_resched;

    (void)condvar_signal_inner(cv, FALSE, &need_resched);

    if (need_resched)
    {
        mk_thread_schedule();
    }

    return 0;
}

/**
 * @brief 唤醒等待队列中所有线程（线程上下文）
 */
int mk_condvar_broadcast(mk_condvar_t *cv)
{
    bool_t need_resched;

    (void)condvar_signal_inner(cv, TRUE, &need_resched);

    if (need_resched)
    {
        mk_thread_schedule();
    }

    return 0;
}

/**
 * @brief 唤醒等待队列中最高优先级的线程（ISR 上下文）
 */
int mk_condvar_signal_from_isr(mk_condvar_t *cv)
{
    bool_t need_resched;

    (void)condvar_signal_inner(cv, FALSE, &need_resched);

    if (need_resched)
    {
        mk_thread_schedule_defer();
    }

    return 0;
}

/**
 * @brief 唤醒等待队列中所有线程（ISR 上下文）
 */
int mk_condvar_broadcast_from_isr(mk_condvar_t *cv)
{
    bool_t need_resched;

    (void)condvar_signal_inner(cv, TRUE, &need_resched);

    if (need_resched)
    {
        mk_thread_schedule_defer();
    }

    return 0;
}

/**
 * @brief 销毁动态创建的条件变量
 */
void mk_condvar_destroy(mk_condvar_t *cv)
{
    bool_t need_resched = FALSE;
    mword_t status;
    mk_thread_t *th;
    int refs;

    status = mk_cpulock_lock();

    /*
     * 仅在最后一个 handle 被释放（handle_refs == 0）时标记对象。
     * 临时引用（如 mk_kobject_ref_inc 持有的线程引用）不影响此判断。
     */
    refs = mk_kobject_handle_ref_val(&cv->kobj);
    if (refs == 0)
    {
        /*
         * 首先设置 kobj_type 哨兵，确保 condvar_wait_inner 中所有
         * 检查点（包括"已提前唤醒"路径和 mk_schedule_timeout_ns
         * 返回后的路径）都能检测到条件变量已被销毁。
         *
         * 必须在唤醒等待者之前设置，否则在"已提前唤醒"路径中
         * 可能漏检并返回 0（成功），而非 -EIDRM。
         */
        cv->kobj.kobj_type = MK_BASE_KOBJ_TYPE;

        /* 唤醒所有等待者 */
        while (!mk_slist_is_empty(&cv->wait_list))
        {
            th = container_of(mk_slist_first(&cv->wait_list), mk_thread_t, wait_node);
            /*
             * mk_thread_force_wakeup 始终调用 __thread_wakeup_common，
             * 无条件摘除 wait_node。对非 SUSPEND（RUNNING）线程也安全：
             * 摘除 wait_node 但跳过就绪队列插入（READY 已置位）。
             * 被摘除的线程通过 is_wait_node_removed 检测并进入
             * "已提前唤醒"路径，检查 kobj_type 哨兵后返回 -EIDRM。
             */
            if (mk_thread_force_wakeup(th))
                need_resched |= TRUE;
        }


        /*
         * 让出 CPU 使被唤醒的等待者有机会运行并释放临时引用。
         *
         * 生命周期保证：每个等待者在 condvar_wait_inner 入口处通过
         * mk_kobject_ref_inc 持有临时引用，返回前在 out_release 通过
         * mk_kobject_release_dec_and_check 释放。mk_thread_schedule()
         * 返回时所有等待者已退出等待路径并释放引用，后续的
         * mk_kobject_list_remove 再递减全局列表引用，最后一个释放者
         * 触发 condvar_release 安全释放内存。
         */
        if (need_resched)
        {
            mk_thread_schedule();

            /*
             * schedule 返回后 wait_list 必须为空：force_wakeup 在唤醒时
             * 已通过 __thread_wakeup_common→mk_slist_del 摘除所有节点，
             * 被唤醒线程在 condvar_wait_inner 中也做了 mk_slist_del+init
             * 清理。若此断言触发，说明存在未正确移除 wait_node 的 bug。
             */
            assert(mk_slist_is_empty(&cv->wait_list));
        }
        mk_cpulock_set(status);
    }
    else
    {
        /*
         * 仍有其他 handle 引用此对象：不标记销毁，
         * 不唤醒等待者。底层对象保持正常运行。
         */
        mk_cpulock_set(status);
    }

    
    /*
     * 从全局对象列表移除。此时：
     * - 若 refs == 0：所有等待者已退出，临时引用已释放，列表引用
     *   递减后由最后的 mk_kobject_release_dec_and_check 触发
     *   condvar_release 自动释放内存。
     * - 若 refs != 0：仅移除列表引用，对象继续存活。
     */
    mk_kobject_list_remove(&cv->kobj);
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_condvar_create);
MK_EXPORT_SYMBOL(mk_condvar_wait);
MK_EXPORT_SYMBOL(mk_condvar_signal);
MK_EXPORT_SYMBOL(mk_condvar_broadcast);
MK_EXPORT_SYMBOL(mk_condvar_destroy);
MK_EXPORT_SYMBOL(mk_condvar_init);
