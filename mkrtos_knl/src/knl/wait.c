/**
 * @file wait.c
 * @author ATShining (1358745329@qq.com)
 * @brief 通用等待队列与超时等待 API 实现
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * mk_schedule_timeout 基于高精度 mk_timer_t 实现超时，
 * 天然适配 full-tickless 模式，不依赖周期性 tick。
 */
#include <wait.h>
#include <thread.h>
#include <scheduler.h>
#include <cpulock.h>
#include <arch.h>
#include <util.h>
#include <err.h>
#include <time.h>
#include <asm/thread_arch.h>
#include <printk.h>
#include <assert.h>

/* ================================================================
 * __thread_wakeup_common — 线程唤醒公因子
 *
 * 将线程从任意等待状态中唤醒：
 * 1. 从等待队列摘除（mk_slist_del 对自循环节点为 no-op）
 * 2. 停止超时定时器
 * 3. 清 blocking_wq
 * 4. 设置状态为 MK_THREAD_READY | reason
 * 5. 加入就绪队列
 *
 * 必须在 cpulock 保护下调用。
 * ================================================================ */

static bool_t __thread_wakeup_common(mk_thread_t *th, int reason)
{
    mk_thread_t *cur = mk_thread_get_current();
    bool_t need_resched = FALSE;

    /*
     * 调用者必须持有 cpulock，防止嵌套中断在 mk_slist_del
     * 两步指针写操作之间看到不一致的链表状态（链表撕裂）。
     * 与 scheduler.c 中 assert(mk_cpulock_get_status()) 模式一致。
     */
    assert(mk_cpulock_get_status());

    mk_slist_del(&th->wait_node);
    mk_slist_init(&th->wait_node);

    mk_timer_stop(&th->sleep_timer);
    th->blocking_wq = NULL;

    if (!(mk_thread_get_status(th) & MK_THREAD_READY))
    {
        mk_thread_set_state(th, MK_THREAD_READY | reason);
        need_resched = mk_scheduler_add(&th->sche);
    }

    if (!need_resched && cur && mk_thread_get_prio(th) > mk_thread_get_prio(cur))
        need_resched = TRUE;

    return need_resched;
}

/* ================================================================
 * mk_schedule_timeout 定时器回调
 * ================================================================ */

/**
 * @brief sleep_timer 到期回调 — 在 SysTick ISR 上下文中执行
 *
 * 仅在线程仍处于 SUSPEND 状态时将其唤醒。
 * 若线程已被 mk_wake_up / mk_mutex_unlock 提前唤醒（状态已为 READY），
 * 则跳过以免重复添加。
 *
 * 不在回调中做上下文切换，仅通过 mk_scheduler_next() 更新 next_sche。
 * 真正的切换由 SysTick ISR 末尾统一调用 mk_thread_schedule() 完成。
 *
 * @note 必须持有 cpulock 保护 __thread_wakeup_common 中的链表操作。
 *       在 Cortex-M 上，高优先级中断可抢占当前 ISR。若在 mk_slist_del
 *       的两步指针写操作之间发生嵌套中断，且高优先级 ISR 访问同一
 *       wait_list，将看到不一致的链表状态导致损坏（死循环/内存错误）。
 */
static bool_t timeout_wake_cb(mk_timer_t *tmr, void *arg)
{
    mk_thread_t *th = container_of(tmr, mk_thread_t, sleep_timer);
    mword_t status;
    bool_t result;

    (void)arg;

    /*
     * cpulock 保护整个 SUSPEND 检查 + 唤醒序列：
     * 1. 防止嵌套中断在 mk_slist_del 中看到不一致链表（链表撕裂）
     * 2. 消除 SUSPEND 检查与 __thread_wakeup_common 之间的竞态窗口
     *    （线程可能在检查通过后、唤醒前被其他 CPU/ISR 改变状态）
     */
    status = mk_cpulock_lock();

    if (!(mk_thread_get_status(th) & MK_THREAD_SUSPEND))
    {
        mk_cpulock_set(status);
        return FALSE;
    }

    /*
     * 使用 __thread_wakeup_common 确保统一唤醒路径。
     * timeout 属于正常唤醒，reason = 0（无 THREAD_WAKEUP_* 标志）。
     */
    result = __thread_wakeup_common(th, 0);
    mk_cpulock_set(status);

    return result;
}

/**
 * @brief 判断是否为有限超时（非零且非永久等待）
 */
static inline bool_t timeout_is_finite(uint64_t timeout_ns)
{
    return (timeout_ns != 0) && (timeout_ns != MK_WAIT_FOREVER_NS);
}

/* ================================================================
 * mk_schedule_timeout_ns — 阻塞当前线程（纳秒精度）
 *
 * 核心实现。基于高精度 mk_timer_t。
 *   timeout_ns = 0            → 不等待，立即返回
 *   timeout_ns = MK_WAIT_FOREVER_NS → 永久等待
 *   其他值                      → 有限超时等待
 *
 * 返回:
 *   >0        剩余纳秒数（正常唤醒）
 *    0        超时到期
 *   -EINTR    被 mk_thread_signal_wakeup 信号唤醒
 *   -ECANCELED 被 mk_thread_force_wakeup 强制唤醒
 * ================================================================ */

int64_t mk_schedule_timeout_ns(uint64_t timeout_ns)
{
    mk_thread_t *cur = mk_thread_get_current();
    uint64_t start_ns;
    mword_t status;

    /* 0 = 不等待，立即返回 */
    if (timeout_ns == 0)
        return 0;

    status = mk_cpulock_lock();
    start_ns = mk_time_now_ns();

    mk_thread_set_state(cur, MK_THREAD_SUSPEND);
    mk_scheduler_del(&cur->sche);

    if (timeout_is_finite(timeout_ns))
    {
        cur->sleep_timer.callback = timeout_wake_cb;
        cur->sleep_timer.arg = NULL;
        mk_timer_start(&cur->sleep_timer, timeout_ns);
    }

    mk_thread_schedule(); /* ----- 挂起 ----- */

    /* ----- 被唤醒 ----- */

    if (timeout_is_finite(timeout_ns))
    {
        mk_timer_stop(&cur->sleep_timer);
    }

    /* 检查异常唤醒原因 */
    {
        mword_t st = mk_thread_get_status(cur);
        if (st & MK_THREAD_WAKEUP_SIGNAL)
        {
            mk_thread_change_state(cur, MK_THREAD_READY,
                                MK_THREAD_WAKEUP_SIGNAL | MK_THREAD_WAKEUP_FORCE);
            mk_cpulock_set(status);
            return -EINTR;
        }
        if (st & MK_THREAD_WAKEUP_FORCE)
        {
            mk_thread_change_state(cur, MK_THREAD_READY,
                                MK_THREAD_WAKEUP_SIGNAL | MK_THREAD_WAKEUP_FORCE);
            mk_cpulock_set(status);
            return -ECANCELED;
        }
    }

    /* 计算剩余纳秒 */
    if (timeout_is_finite(timeout_ns))
    {
        uint64_t now_ns = mk_time_now_ns();
        uint64_t elapsed_ns = now_ns - start_ns;

        if (elapsed_ns >= timeout_ns)
        {
            mk_cpulock_set(status);
            return 0;  /* 超时 */
        }

        uint64_t remaining_ns = timeout_ns - elapsed_ns;
        mk_cpulock_set(status);
        return (int64_t)remaining_ns;
    }

    mk_cpulock_set(status);
    return 1;  /* 永久等待被正常唤醒 */
}

/* ================================================================
 * mk_schedule_timeout — 基于 mk_schedule_timeout_ns 的 tick 兼容包装
 *
 *   ticks = 0            → 不等待，立即返回
 *   ticks = MK_WAIT_FOREVER → 永久等待
 *   其他值                → 有限 tick 等待
 * ================================================================ */

mword_t mk_schedule_timeout(umword_t ticks)
{
    if (ticks == 0)
        return 0;  /* 不等待 */

    if (ticks == MK_WAIT_FOREVER)
        return (mword_t)mk_schedule_timeout_ns(MK_WAIT_FOREVER_NS);

    uint64_t timeout_ns = mk_time_ticks_to_ns(ticks);
    int64_t remaining_ns = mk_schedule_timeout_ns(timeout_ns);

    if (remaining_ns <= 0)
        return (mword_t)remaining_ns;

    return (mword_t)mk_time_ns_to_ticks((uint64_t)remaining_ns);
}

/* ================================================================
 * mk_wake_up — 唤醒等待队列中的第一个等待者
 *
 * 可在线程或 ISR 上下文中调用。
 * 仅返回是否需要调度，不在此处做上下文切换。
 * 调用者负责根据返回值决定何时调用 mk_thread_schedule()。
 * ================================================================ */

bool_t mk_wake_up(mk_wait_queue_t *wq)
{
    mword_t status;
    mk_thread_t *waiter;
    bool_t need_resched = FALSE;

    status = mk_cpulock_lock();

    if (mk_slist_is_empty(&wq->wait_list))
    {
        mk_cpulock_set(status);
        return FALSE;
    }

    {
        mk_slist_head_t *first = mk_slist_first(&wq->wait_list);
        waiter = container_of(first, mk_thread_t, wait_node);
    }

    need_resched = __thread_wakeup_common(waiter, 0);

    mk_cpulock_set(status);

    return need_resched;
}

/* ================================================================
 * mk_wake_up_all — 唤醒等待队列中的所有等待者
 *
 * 与 mk_wake_up 相同的上下文自适应调度策略。
 * ================================================================ */

bool_t mk_wake_up_all(mk_wait_queue_t *wq)
{
    mword_t status;
    bool_t need_resched = FALSE;

    status = mk_cpulock_lock();

    while (!mk_slist_is_empty(&wq->wait_list))
    {
        mk_slist_head_t *first = mk_slist_first(&wq->wait_list);
        mk_thread_t *waiter = container_of(first, mk_thread_t, wait_node);

        if (__thread_wakeup_common(waiter, 0))
            need_resched = TRUE;
    }

    mk_cpulock_set(status);

    return need_resched;
}

/* ================================================================
 * __mk_wait_event_sleep_ns — MK_WAIT_EVENT_TIMEOUT_NS 的内部实现（纳秒版）
 * ================================================================ */

int64_t __mk_wait_event_sleep_ns(mk_wait_queue_t *wq, uint64_t timeout_ns)
{
    mk_thread_t *cur = mk_thread_get_current();
    int64_t remaining;
    mword_t status;

    status = mk_cpulock_lock();

    cur->blocking_wq = wq;
    mk_slist_add_append(&wq->wait_list, &cur->wait_node);

    remaining = mk_schedule_timeout_ns(timeout_ns);

    if (remaining < 0)
    {
        if (cur->blocking_wq == wq)
        {
            mk_slist_del(&cur->wait_node);
            mk_slist_init(&cur->wait_node);
            cur->blocking_wq = NULL;
        }
        mk_cpulock_set(status);
        return remaining;
    }

    if (cur->blocking_wq == wq)
    {
        mk_slist_del(&cur->wait_node);
        mk_slist_init(&cur->wait_node);
        cur->blocking_wq = NULL;
    }
    mk_cpulock_set(status);

    return remaining;
}

/* ================================================================
 * __mk_wait_event_sleep — 将当前线程加入等待队列并阻塞（tick 版）
 *
 *   timeout_ticks = 0            → 不等待，立即返回 -ETIMEDOUT
 *   timeout_ticks = MK_WAIT_FOREVER → 永久等待
 *   其他值                        → 有限 tick 等待
 *
 * 独立实现而非包装 __mk_wait_event_sleep_ns，因为调用方
 * （MK_WAIT_EVENT_TIMEOUT 宏）期望返回值是剩余 tick 数。
 * ================================================================ */

mword_t __mk_wait_event_sleep(mk_wait_queue_t *wq, umword_t timeout_ticks)
{
    uint64_t timeout_ns;
    int64_t remaining_ns;

    if (timeout_ticks == 0)
        return (mword_t)-ETIMEDOUT;  /* 不等待 */

    if (timeout_ticks == MK_WAIT_FOREVER)
        timeout_ns = MK_WAIT_FOREVER_NS;
    else
        timeout_ns = mk_time_ticks_to_ns(timeout_ticks);

    remaining_ns = __mk_wait_event_sleep_ns(wq, timeout_ns);

    if (remaining_ns <= 0)
        return (mword_t)remaining_ns;

    if (timeout_ticks == MK_WAIT_FOREVER)
        return 1;  /* 永久等待被正常唤醒 */

    return (mword_t)mk_time_ns_to_ticks((uint64_t)remaining_ns);
}

/* ================================================================
 * 优先级排序等待队列 — 供信号量、消息队列等同步原语复用
 * ================================================================ */

/**
 * @brief 将线程按优先级降序插入等待队列
 */
void mk_wait_add_waiter_prio(mk_slist_head_t *head, mk_thread_t *th)
{
    mk_thread_t *entry;

    mk_slist_foreach(entry, head, wait_node)
    {
        if (mk_thread_get_prio(th) > mk_thread_get_prio(entry))
        {
            mk_slist_add(entry->wait_node.prev, &th->wait_node);
            return;
        }
    }
    mk_slist_add_append(head, &th->wait_node);
}

/**
 * @brief 唤醒等待队列中最高优先级的线程
 */
mk_thread_t *mk_wait_wake_highest_prio(mk_slist_head_t *head, bool_t *need_resched)
{
    mk_thread_t *waiter;
    mk_slist_head_t *first;

    if (mk_slist_is_empty(head))
    {
        return NULL;
    }

    first = mk_slist_first(head);
    waiter = container_of(first, mk_thread_t, wait_node);

    *need_resched = __thread_wakeup_common(waiter, 0);

    return waiter;
}

/* ================================================================
 * mk_thread_signal_wakeup — 信号唤醒指定线程
 * ================================================================ */

bool_t mk_thread_signal_wakeup(mk_thread_t *th)
{
    mword_t status;
    bool_t need_resched;

    status = mk_cpulock_lock();

    /*
     * 始终调用 __thread_wakeup_common，不对 SUSPEND 做前置检查。
     * __thread_wakeup_common 对非 SUSPEND（RUNNING）线程是安全的：
     * - 摘除 wait_node 并自循环（关键操作）
     * - 停止定时器（未启动 = no-op）
     * - 清 blocking_wq
     * - RUNNING 线程已置 READY，跳过就绪队列插入，不会重复调度
     *
     * 调用者无需处理"线程未挂起"的特殊情况。
     */
    need_resched = __thread_wakeup_common(th, MK_THREAD_WAKEUP_SIGNAL);

    mk_cpulock_set(status);

    return need_resched;
}

/* ================================================================
 * mk_thread_force_wakeup — 强制唤醒指定线程
 * ================================================================ */

bool_t mk_thread_force_wakeup(mk_thread_t *th)
{
    mword_t status;
    bool_t need_resched;

    status = mk_cpulock_lock();

    /*
     * 始终调用 __thread_wakeup_common，不对 SUSPEND 做前置检查。
     * 原理同 mk_thread_signal_wakeup：__thread_wakeup_common 对
     * 非 SUSPEND（RUNNING）线程安全 — 摘除 wait_node，但因 READY
     * 已置位跳过就绪队列插入。
     *
     * 返回值：TRUE = 需要上下文切换，FALSE = 不需要。
     */
    need_resched = __thread_wakeup_common(th, MK_THREAD_WAKEUP_FORCE);

    mk_cpulock_set(status);

    return need_resched;
}