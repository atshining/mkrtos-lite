/**
 * @file wait.c
 * @author ATShining (1358745329@qq.com)
 * @brief 通用等待队列与超时等待 API 实现
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * schedule_timeout 基于高精度 timer_t 实现超时，
 * 天然适配 full-tickless 模式，不依赖周期性 tick。
 */
#include <wait.h>
#include <thread.h>
#include <scheduler.h>
#include <cpulock.h>
#include <arch.h>
#include <util.h>
#include <err.h>
#include <asm/thread_arch.h>

/* ================================================================
 * __thread_wakeup_common — 线程唤醒公因子
 *
 * 将线程从任意等待状态中唤醒：
 * 1. 从等待队列摘除（slist_del 对自循环节点为 no-op）
 * 2. 停止超时定时器
 * 3. 清 blocking_wq
 * 4. 设置状态为 THREAD_READY | reason
 * 5. 加入就绪队列
 *
 * 必须在 cpulock 保护下调用。
 * ================================================================ */

static bool_t __thread_wakeup_common(thread_t *th, int reason)
{
    thread_t *cur = thread_get_current();
    bool_t need_resched = FALSE;

    slist_del(&th->wait_node);
    slist_init(&th->wait_node);

    timer_stop(&th->sleep_timer);
    th->blocking_wq = NULL;

    if (!(thread_get_status(th) & THREAD_READY))
    {
        thread_set_state(th, THREAD_READY | reason);
        need_resched = scheduler_add(&th->sche);
    }

    if (!need_resched && cur && thread_get_prio(th) > thread_get_prio(cur))
        need_resched = TRUE;

    return need_resched;
}

/* ================================================================
 * schedule_timeout 定时器回调
 * ================================================================ */

/**
 * @brief sleep_timer 到期回调 — 在 SysTick ISR 上下文中执行
 *
 * 仅在线程仍处于 SUSPEND 状态时将其唤醒。
 * 若线程已被 wake_up / mutex_unlock 提前唤醒（状态已为 READY），
 * 则跳过以免重复添加。
 *
 * 不在回调中做上下文切换，仅通过 scheduler_next() 更新 next_sche。
 * 真正的切换由 SysTick ISR 末尾统一调用 thread_schedule() 完成。
 */
static bool_t timeout_wake_cb(timer_t *tmr, void *arg)
{
    thread_t *th = container_of(tmr, thread_t, sleep_timer);
    (void)arg;

    if (!(thread_get_status(th) & THREAD_SUSPEND))
        return FALSE;

    /*
     * 使用 __thread_wakeup_common 确保统一唤醒路径。
     * timeout 属于正常唤醒，reason = 0（无 THREAD_WAKEUP_* 标志）。
     */
    return __thread_wakeup_common(th, 0);
}

/* ================================================================
 * schedule_timeout — 阻塞当前线程
 * ================================================================ */

mword_t schedule_timeout(umword_t ticks)
{
    thread_t *cur = thread_get_current();
    umword_t start;
    mword_t status;

    status = cpulock_lock();
    start = sys_tick_cnt_get();

    thread_set_state(cur, THREAD_SUSPEND);
    scheduler_del(&cur->sche);

    if (ticks > 0)
    {
        uint64_t timeout_ns = (uint64_t)ticks *
                              (1000000000ULL / CONFIG_SYS_SCHE_HZ);

        cur->sleep_timer.callback = timeout_wake_cb;
        cur->sleep_timer.arg = NULL;
        timer_start(&cur->sleep_timer, timeout_ns);
    }

    thread_schedule(); /* ----- 挂起 ----- */

    /* ----- 被唤醒 ----- */

    if (ticks > 0)
    {
        timer_stop(&cur->sleep_timer);
    }

    /* 检查异常唤醒原因 */
    {
        mword_t st = thread_get_status(cur);
        if (st & THREAD_WAKEUP_SIGNAL)
        {
            thread_change_state(cur, THREAD_READY,
                                THREAD_WAKEUP_SIGNAL | THREAD_WAKEUP_FORCE);
            cpulock_set(status);
            return -EINTR;
        }
        if (st & THREAD_WAKEUP_FORCE)
        {
            thread_change_state(cur, THREAD_READY,
                                THREAD_WAKEUP_SIGNAL | THREAD_WAKEUP_FORCE);
            cpulock_set(status);
            return -ECANCELED;
        }
    }

    /* 正常唤醒 */
    if (ticks > 0)
    {
        umword_t now = sys_tick_cnt_get();
        umword_t elapsed = now - start;
        umword_t remaining = (elapsed >= ticks) ? 0 : (ticks - elapsed);

        cpulock_set(status);
        return (mword_t)remaining;
    }

    cpulock_set(status);
    return 1;
}

/* ================================================================
 * wake_up — 唤醒等待队列中的第一个等待者
 *
 * 可在线程或 ISR 上下文中调用。
 * 仅返回是否需要调度，不在此处做上下文切换。
 * 调用者负责根据返回值决定何时调用 thread_schedule()。
 * ================================================================ */

bool_t wake_up(wait_queue_t *wq)
{
    mword_t status;
    thread_t *waiter;
    bool_t need_resched = FALSE;

    status = cpulock_lock();

    if (slist_is_empty(&wq->wait_list))
    {
        cpulock_set(status);
        return FALSE;
    }

    {
        slist_head_t *first = slist_first(&wq->wait_list);
        waiter = container_of(first, thread_t, wait_node);
    }

    need_resched = __thread_wakeup_common(waiter, 0);

    cpulock_set(status);

    return need_resched;
}

/* ================================================================
 * wake_up_all — 唤醒等待队列中的所有等待者
 *
 * 与 wake_up 相同的上下文自适应调度策略。
 * ================================================================ */

bool_t wake_up_all(wait_queue_t *wq)
{
    mword_t status;
    bool_t need_resched = FALSE;

    status = cpulock_lock();

    while (!slist_is_empty(&wq->wait_list))
    {
        slist_head_t *first = slist_first(&wq->wait_list);
        thread_t *waiter = container_of(first, thread_t, wait_node);

        if (__thread_wakeup_common(waiter, 0))
            need_resched = TRUE;
    }

    cpulock_set(status);

    return need_resched;
}

/* ================================================================
 * __wait_event_sleep — wait_event_timeout 的内部实现
 * ================================================================ */

mword_t __wait_event_sleep(wait_queue_t *wq, umword_t timeout_ticks)
{
    thread_t *cur = thread_get_current();
    mword_t remaining;
    mword_t status;

    status = cpulock_lock();

    cur->blocking_wq = wq;
    slist_add_append(&wq->wait_list, &cur->wait_node);

    remaining = schedule_timeout(timeout_ticks);

    if (remaining < 0)
    {
        if (cur->blocking_wq == wq)
        {
            slist_del(&cur->wait_node);
            slist_init(&cur->wait_node);
            cur->blocking_wq = NULL;
        }
        cpulock_set(status);
        return remaining;
    }

    if (cur->blocking_wq == wq)
    {
        slist_del(&cur->wait_node);
        slist_init(&cur->wait_node);
        cur->blocking_wq = NULL;
    }
    cpulock_set(status);

    return remaining;
}

/* ================================================================
 * 优先级排序等待队列 — 供信号量、消息队列等同步原语复用
 * ================================================================ */

/**
 * @brief 将线程按优先级降序插入等待队列
 */
void wait_add_waiter_prio(slist_head_t *head, thread_t *th)
{
    thread_t *entry;

    slist_foreach(entry, head, wait_node)
    {
        if (thread_get_prio(th) > thread_get_prio(entry))
        {
            slist_add(entry->wait_node.prev, &th->wait_node);
            return;
        }
    }
    slist_add_append(head, &th->wait_node);
}

/**
 * @brief 唤醒等待队列中最高优先级的线程
 */
thread_t *wait_wake_highest_prio(slist_head_t *head, bool_t *need_resched)
{
    thread_t *waiter;
    slist_head_t *first;

    if (slist_is_empty(head))
    {
        return NULL;
    }

    first = slist_first(head);
    waiter = container_of(first, thread_t, wait_node);

    *need_resched = __thread_wakeup_common(waiter, 0);

    return waiter;
}

/* ================================================================
 * thread_signal_wakeup — 信号唤醒指定线程
 * ================================================================ */

bool_t thread_signal_wakeup(thread_t *th)
{
    mword_t status;
    bool_t need_resched;

    status = cpulock_lock();

    if (!(thread_get_status(th) & THREAD_SUSPEND))
    {
        cpulock_set(status);
        return FALSE;
    }

    need_resched = __thread_wakeup_common(th, THREAD_WAKEUP_SIGNAL);

    cpulock_set(status);

    return need_resched;
}

/* ================================================================
 * thread_force_wakeup — 强制唤醒指定线程
 * ================================================================ */

bool_t thread_force_wakeup(thread_t *th)
{
    mword_t status;
    bool_t need_resched;

    status = cpulock_lock();

    if (!(thread_get_status(th) & THREAD_SUSPEND))
    {
        cpulock_set(status);
        return FALSE;
    }

    need_resched = __thread_wakeup_common(th, THREAD_WAKEUP_FORCE);

    cpulock_set(status);

    return need_resched;
}