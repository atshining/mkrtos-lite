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
#include <asm/thread_arch.h>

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
    thread_t *cur;
    bool_t need_sched;
    (void)arg;

    if (!(thread_get_status(th) & THREAD_SUSPEND))
        return FALSE;

    thread_set_state(th, THREAD_READY);
    need_sched = scheduler_add(&th->sche);

    cur = thread_get_current();
    if (!need_sched && cur && thread_get_prio(th) > thread_get_prio(cur))
        need_sched = TRUE;

    /*
     * 返回值由 timer_process_expired 收集，
     * 最终由 SysTick ISR 末尾统一调用 thread_schedule()。
     */
    return need_sched;
}

/* ================================================================
 * schedule_timeout — 阻塞当前线程
 * ================================================================ */

umword_t schedule_timeout(umword_t ticks)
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

        /*
         * 只需设置回调：sleep_timer 在 thread_init 中已完成
         * timer_init，且上次 timer_stop 已将其安全移出链表。
         * timer_start 内部处理 RUNNING/FIRED 状态的重新入列。
         */
        cur->sleep_timer.callback = timeout_wake_cb;
        cur->sleep_timer.arg = NULL;
        timer_start(&cur->sleep_timer, timeout_ns);
    }
    /* ticks == 0: 永久等待，不启动定时器 */

    thread_schedule(); /* ----- 挂起 ----- */

    /* ----- 被唤醒 ----- */

    if (ticks > 0)
    {
        timer_stop(&cur->sleep_timer);

        umword_t now = sys_tick_cnt_get();
        umword_t elapsed = now - start;
        umword_t remaining = (elapsed >= ticks) ? 0 : (ticks - elapsed);

        cpulock_set(status);
        return remaining;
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
    thread_t *cur;

    status = cpulock_lock();
    cur = thread_get_current();

    if (slist_is_empty(&wq->wait_list))
    {
        cpulock_set(status);
        return FALSE;
    }

    {
        slist_head_t *first = slist_first(&wq->wait_list);
        waiter = container_of(first, thread_t, wait_node);

        slist_del(&waiter->wait_node);
        slist_init(&waiter->wait_node);
    }

    timer_stop(&waiter->sleep_timer);
    waiter->blocking_wq = NULL;

    if (!(thread_get_status(waiter) & THREAD_READY))
    {
        thread_set_state(waiter, THREAD_READY);
        need_resched = scheduler_add(&waiter->sche);
    }

    if (cur && thread_get_prio(waiter) > thread_get_prio(cur))
        need_resched = TRUE;

    cpulock_set(status);

    /*
     * 仅返回是否需要调度，由调用者决定何时切换：
     * - 线程上下文：调用者用返回值调 thread_schedule()
     * - ISR 上下文：返回值层层传递，最终由 ISR 末尾统一切换
     */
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
    thread_t *cur;

    status = cpulock_lock();
    cur = thread_get_current();

    while (!slist_is_empty(&wq->wait_list))
    {
        slist_head_t *first;
        thread_t *waiter;

        first = slist_first(&wq->wait_list);
        waiter = container_of(first, thread_t, wait_node);

        slist_del(&waiter->wait_node);
        slist_init(&waiter->wait_node);

        timer_stop(&waiter->sleep_timer);
        waiter->blocking_wq = NULL;

        if (!(thread_get_status(waiter) & THREAD_READY))
        {
            thread_set_state(waiter, THREAD_READY);
            if (scheduler_add(&waiter->sche))
                need_resched = TRUE;
        }

        if (cur && thread_get_prio(waiter) > thread_get_prio(cur))
            need_resched = TRUE;
    }

    cpulock_set(status);

    return need_resched;
}

/* ================================================================
 * __wait_event_sleep — wait_event_timeout 的内部实现
 * ================================================================ */

umword_t __wait_event_sleep(wait_queue_t *wq, umword_t timeout_ticks)
{
    thread_t *cur = thread_get_current();
    umword_t remaining;
    mword_t status;

    status = cpulock_lock();

    cur->blocking_wq = wq;
    slist_add_append(&wq->wait_list, &cur->wait_node);

    /*
     * 关键：不释放 cpulock 直接进入 schedule_timeout。
     * 若在添加到队列与挂起之间释放锁，wake_up 可能在
     * schedule_timeout(0) 无定时器挂起前抢先完成唤醒 →
     * 线程永久挂死。
     *
     * schedule_timeout 内部嵌套 cpulock_lock/cpulock_set 为
     * no-op（中断已关闭），与 mutex_lock_inner 的调用模式一致。
     */
    remaining = schedule_timeout(timeout_ticks);

    /*
     * schedule_timeout 返回后 cpulock 仍锁定。
     * 若 wake_up / mutex_unlock 已将 blocking_wq 置 NULL，
     * 说明线程被外部事件唤醒（非超时），跳过队列清理。
     */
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
    thread_t *cur = thread_get_current();
    thread_t *waiter;
    slist_head_t *first;

    if (slist_is_empty(head))
    {
        return NULL;
    }

    first = slist_first(head);
    waiter = container_of(first, thread_t, wait_node);

    slist_del(&waiter->wait_node);
    slist_init(&waiter->wait_node);

    timer_stop(&waiter->sleep_timer);

    thread_set_state(waiter, THREAD_READY);
    *need_resched = scheduler_add(&waiter->sche);

    if (!*need_resched && cur && thread_get_prio(waiter) > thread_get_prio(cur))
    {
        *need_resched = TRUE;
    }

    return waiter;
}