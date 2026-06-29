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
 * __thread_wakeup_common 会调用 slist_del 将节点摘除，使节点自循环
 * （next 指向自身）。此谓词在线程被唤醒后在 cpulock 内使用，
 * 区分"仍在等待队列中"和"已被 signal/broadcast 移除"两种状态。
 */
static inline bool_t is_wait_node_removed(thread_t *th)
{
    return th->wait_node.next == &th->wait_node;
}

/* ================================================================
 * 公共 API
 * ================================================================ */

/**
 * @brief 初始化静态分配的条件变量
 */
void condvar_init(condvar_t *cv)
{
    kobject_init(&cv->kobj, CONDVAR_KOBJ_TYPE);
    slist_init(&cv->wait_list);
    kobject_set_name(&cv->kobj, "cv");
}

/**
 * @brief 动态创建条件变量
 */
static bool_t condvar_release(kobject_t *kobj)
{
    condvar_t *cv = container_of(kobj, condvar_t, kobj);
    kmem_free(cv);
    return FALSE;
}

condvar_t *condvar_create(void)
{
    condvar_t *cv = kmem_alloc(sizeof(condvar_t));
    if (!cv)
    {
        return NULL;
    }
    condvar_init(cv);
    cv->kobj.release = condvar_release;
    kobject_list_add(&cv->kobj);
    return cv;
}

/**
 * @brief 创建/打开命名条件变量（跨进程共享）
 */
condvar_t *condvar_create_named(const char *name, bool_t *existed)
{
    kobject_t *existing;
    condvar_t *cv;

    if (!name)
        return NULL;

    /* 若同名 condvar 已存在，直接返回 */
    existing = sync_name_lookup(name, CONDVAR_KOBJ_TYPE);
    if (existing)
    {
        if (existed)
            *existed = TRUE;
        return container_of(existing, condvar_t, kobj);
    }

    /* 创建新 condvar */
    cv = condvar_create();
    if (!cv)
        return NULL;

    /* 注册名称 → kobject 映射 */
    if (sync_name_register(name, &cv->kobj, CONDVAR_KOBJ_TYPE) < 0)
    {
        /* 注册失败：销毁对象 */
        kobject_list_remove(&cv->kobj);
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
 * @param timeout_ns 超时纳秒数。0=不等待，WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EPERM 未持有 mutex，
 *         -EIDRM 已销毁，-EINTR 信号唤醒，-ECANCELED 强制唤醒
 */
static int condvar_wait_inner(condvar_t *cv, mutex_t *mtx, uint64_t timeout_ns)
{
    thread_t *cur = thread_get_current();
    mword_t status;
    int64_t ret;
    int result;

    /* 验证当前线程持有 mutex */
    if (mtx->holder != cur)
        return -EPERM;

    /*
     * 零超时快速路径：timeout_ns == 0 表示不等待，释放 mutex 后
     * 立即重获取并返回 -ETIMEDOUT。无需加入 wait_list，
     * 也无需引用计数保护（不阻塞，cv 不会被异步释放）。
     */
    if (timeout_ns == 0)
    {
        mutex_unlock(mtx);
        mutex_lock(mtx);
        return -ETIMEDOUT;
    }

    /*
     * 增加 cv 的引用计数，防止在 wait 期间被 condvar_destroy 释放内存。
     * ref_counter_inc 基于 atomic_inc，无需 cpulock 保护。
     * 返回前通过 kobject_release_dec_and_check 释放引用。
     */
    kobject_ref_inc(&cv->kobj);

    /*
     * 关键顺序：
     * 1. cpulock 保护下将当前线程加入 wait_list
     * 2. 释放 cpulock 和 mutex
     *
     * 若先释放 mutex 再加入 wait_list，signal 可能在间隙中丢失
     * （classic lost wakeup）：signal 检查 wait_list 时线程尚未加入，
     * 唤醒无人，随后线程加入等待并永久休眠。
     */
    status = cpulock_lock();

    /*
     * 检查条件变量是否在加锁期间已被销毁。
     * 此时 mutex 仍由当前线程持有（尚未调用 mutex_unlock），
     * 保持锁状态不变直接返回，由调用者负责解锁。
     */
    if (cv->kobj.kobj_type != CONDVAR_KOBJ_TYPE)
    {
        cpulock_set(status);
        result = -EIDRM;
        goto out_release;
    }

    /* 将当前线程加入优先级等待队列（在 cpulock 保护下，signal 可见） */
    wait_add_waiter_prio(&cv->wait_list, cur);

    /* 释放 cpulock，使 signal/broadcast 可以进入临界区 */
    cpulock_set(status);

    /*
     * 释放 mutex。
     * 此时线程已在 wait_list 中，若 mutex_unlock 触发调度或期间
     * 有 signal 到达，signal 能在 wait_list 中找到本线程并正确唤醒。
     * mutex_unlock 必须在 cpulock 外调用（内部可能 thread_schedule）。
     */
    mutex_unlock(mtx);

    /*
     * 重新获取 cpulock，检查在 mutex_unlock 期间是否已有 signal 到达。
     * signal 通过 __thread_wakeup_common 唤醒时会调用 slist_del 将
     * wait_node 从链表摘除（变为自循环）。若 wait_node 已自循环，
     * 说明已被提前唤醒，无需再阻塞。
     */
    status = cpulock_lock();

    /*
     * 再次检查 cv 是否在 mutex_unlock 期间被 destroy。
     * condvar_destroy 会设置 kobj_type = BASE_KOBJ_TYPE 并唤醒所有等待者。
     */
    if (cv->kobj.kobj_type != CONDVAR_KOBJ_TYPE)
    {
        /* destroy 已通过 wait_wake_highest_prio 将我们移出 wait_list */
        slist_del(&cur->wait_node);   /* no-op 若已自循环 */
        slist_init(&cur->wait_node);
        cpulock_set(status);
        mutex_lock(mtx);
        result = -EIDRM;
        goto out_release;
    }

    /*
     * 检查是否在 mutex_unlock 期间已被 signal/broadcast 唤醒。
     * wait_node 自循环 = 已被 __thread_wakeup_common 从 wait_list 移除。
     */
    if (is_wait_node_removed(cur))
    {
        /* 已被唤醒：跳过阻塞，直接进入唤醒后处理 */
        cpulock_set(status);
        /* 重新获取 mutex（signal 方可能正持有） */
        mutex_lock(mtx);
        result = 0;
        goto out_release;
    }

    /* 未被提前唤醒：阻塞等待 signal/broadcast 或超时 */
    ret = schedule_timeout_ns(timeout_ns);

    /* ================================================================
     * 被唤醒后处理
     *
     * schedule_timeout_ns 返回时已重新持有 cpulock，
     * 可以安全地检查 wait_node 状态判断唤醒原因。
     * ================================================================ */

    if (ret < 0)
    {
        /*
         * 异常唤醒路径：
         * - -ECANCELED: 线程被 force_wakeup（线程退出/任务销毁等）
         * - -EINTR:     线程被 signal_wakeup
         */
        slist_del(&cur->wait_node);   /* no-op 若已自循环 */
        slist_init(&cur->wait_node);

        cpulock_set(status);
        mutex_lock(mtx);
        result = (int)ret;
        goto out_release;
    }

    if (ret == 0)
    {
        /*
         * 超时唤醒：schedule_timeout_ns 返回 0 表示超时到期。
         * 等待者仍在 wait_list 中，需要自行移除。
         */
        slist_del(&cur->wait_node);
        slist_init(&cur->wait_node);

        cpulock_set(status);
        mutex_lock(mtx);
        result = -ETIMEDOUT;
        goto out_release;
    }

    /*
     * ret > 0：被 signal/broadcast 正常唤醒。
     * wait_node 已被 __thread_wakeup_common 从 wait_list 移除并自循环。
     */
    slist_init(&cur->wait_node);

    /*
     * 检查条件变量是否在等待期间被销毁（destroy 哨兵）。
     * 由于持有引用计数，cv 内存仍然有效。
     */
    if (cv->kobj.kobj_type != CONDVAR_KOBJ_TYPE)
    {
        cpulock_set(status);
        mutex_lock(mtx);
        result = -EIDRM;
        goto out_release;
    }

    cpulock_set(status);
    mutex_lock(mtx);
    result = 0;

out_release:
    kobject_release_dec_and_check(&cv->kobj);
    return result;
}

/**
 * @brief 等待条件变量（永久等待）
 */
int condvar_wait(condvar_t *cv, mutex_t *mtx)
{
    return condvar_wait_inner(cv, mtx, WAIT_FOREVER_NS);
}

/**
 * @brief 等待条件变量，带毫秒超时
 */
int condvar_wait_timeout(condvar_t *cv, mutex_t *mtx, umword_t timeout_ms)
{
    if (timeout_ms == WAIT_FOREVER)
        return condvar_wait_inner(cv, mtx, WAIT_FOREVER_NS);
    return condvar_wait_inner(cv, mtx, MS_TO_NS(timeout_ms));
}

/**
 * @brief 等待条件变量，带纳秒超时
 */
int condvar_wait_timeout_ns(condvar_t *cv, mutex_t *mtx, uint64_t timeout_ns)
{
    return condvar_wait_inner(cv, mtx, timeout_ns);
}

/**
 * @brief 唤醒内部实现 — 公共逻辑
 *
 * 完成等待者唤醒，通过 @p need_resched 返回是否需要调度。
 * 调用者负责根据上下文选择 thread_schedule() 或 thread_schedule_defer()。
 *
 * @param cv          条件变量
 * @param wake_all    TRUE=唤醒全部 (broadcast), FALSE=唤醒一个 (signal)
 * @param need_resched 输出：是否需要上下文切换
 * @return 0 成功（包括无等待者的 no-op 情况）
 */
static int condvar_signal_inner(condvar_t *cv, bool_t wake_all,
                                 bool_t *need_resched)
{
    mword_t status;

    *need_resched = FALSE;
    status = cpulock_lock();

    if (slist_is_empty(&cv->wait_list))
    {
        cpulock_set(status);
        return 0;
    }

    if (wake_all)
    {
        /* broadcast: 唤醒所有等待者 */
        while (!slist_is_empty(&cv->wait_list))
        {
            bool_t resched_one;
            wait_wake_highest_prio(&cv->wait_list, &resched_one);
            if (resched_one)
                *need_resched = TRUE;
        }
    }
    else
    {
        /* signal: 唤醒最高优先级等待者 */
        wait_wake_highest_prio(&cv->wait_list, need_resched);
    }

    cpulock_set(status);
    return 0;
}

/**
 * @brief 唤醒等待队列中最高优先级的线程（线程上下文）
 */
int condvar_signal(condvar_t *cv)
{
    bool_t need_resched;

    (void)condvar_signal_inner(cv, FALSE, &need_resched);

    if (need_resched)
    {
        thread_schedule();
    }

    return 0;
}

/**
 * @brief 唤醒等待队列中所有线程（线程上下文）
 */
int condvar_broadcast(condvar_t *cv)
{
    bool_t need_resched;

    (void)condvar_signal_inner(cv, TRUE, &need_resched);

    if (need_resched)
    {
        thread_schedule();
    }

    return 0;
}

/**
 * @brief 唤醒等待队列中最高优先级的线程（ISR 上下文）
 */
int condvar_signal_from_isr(condvar_t *cv)
{
    bool_t need_resched;

    (void)condvar_signal_inner(cv, FALSE, &need_resched);

    if (need_resched)
    {
        thread_schedule_defer();
    }

    return 0;
}

/**
 * @brief 唤醒等待队列中所有线程（ISR 上下文）
 */
int condvar_broadcast_from_isr(condvar_t *cv)
{
    bool_t need_resched;

    (void)condvar_signal_inner(cv, TRUE, &need_resched);

    if (need_resched)
    {
        thread_schedule_defer();
    }

    return 0;
}

/**
 * @brief 销毁动态创建的条件变量
 */
void condvar_destroy(condvar_t *cv)
{
    bool_t need_resched = FALSE;
    mword_t status;
    thread_t *th;

    status = cpulock_lock();

    /* 唤醒所有等待者 */
    while (!slist_is_empty(&cv->wait_list))
    {
        th = container_of(slist_first(&cv->wait_list), thread_t, wait_node);
        if (thread_force_wakeup(th))
            need_resched |= TRUE;
    }

    /*
     * 设置 kobj_type 为 BASE_KOBJ_TYPE 作为哨兵，使被唤醒的等待者
     * 在 condvar_wait_inner 中能检测到条件变量已被销毁并返回 -EIDRM。
     */
    cv->kobj.kobj_type = BASE_KOBJ_TYPE;
    cpulock_set(status);

    /*
     * 让出 CPU 使被唤醒的等待者有机会运行，
     * 确保它们在条件变量内存被释放前安全退出。
     */
    if (need_resched)
    {
        thread_schedule();
    }

    /*
     * 从全局对象列表移除，kobject_list_remove 内部会递减引用计数，
     * 当计数归零时自动调用 condvar_release 释放内存。
     */
    kobject_list_remove(&cv->kobj);
}
