/**
 * @file timer.c
 * @author ATShining (1358745329@qq.com)
 * @brief 高精度软件定时器模块实现
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 基于 64-bit 纳秒时间基准 (g_time_ns) 的软件定时器。
 * 定时器回调在 SysTick ISR 上下文中执行（关中断环境），
 * 因此回调应尽量简短，避免长时间关中断。
 */

#include <timer.h>
#include <arch.h>
#include <cpulock.h>
#include <auto_call.h>
#include <util.h>

/* ================================================================
 * 全局定时器链表（按 expiry_ns 升序排列）
 * ================================================================ */

static slist_head_t timer_list;

/* ================================================================
 * 内部辅助函数
 * ================================================================ */

/**
 * @brief 将定时器按 expiry_ns 升序插入链表
 */
static void timer_insert_sorted(timer_t *tmr)
{
    timer_t *entry;

    slist_foreach(entry, &timer_list, node)
    {
        if (tmr->expiry_ns < entry->expiry_ns)
        {
            slist_add(entry->node.prev, &tmr->node);
            return;
        }
    }
    /* 未找到更大的，追加到末尾 */
    slist_add_append(&timer_list, &tmr->node);
}

/* ================================================================
 * 公共 API
 * ================================================================ */

/**
 * @brief 初始化定时器子系统
 */
void timer_subsys_init(void)
{
    slist_init(&timer_list);
}
INIT_KOBJ(timer_subsys_init);

/**
 * @brief 初始化定时器对象
 */
void timer_init(timer_t *tmr, timer_callback_t callback, void *arg)
{
    slist_init(&tmr->node);
    tmr->expiry_ns = 0;
    tmr->period_ns = 0;
    tmr->callback  = callback;
    tmr->arg       = arg;
    tmr->state     = TIMER_STOPPED;
}

/**
 * @brief 启动单次定时器
 */
void timer_start(timer_t *tmr, uint64_t timeout_ns)
{
    mword_t status;

    status = cpulock_lock();

    /*
     * 若已在运行或正在回调中（TIMER_FIRED），先从链表中移除。
     * TIMER_FIRED 出现在 process_expired 回调内部修改定时器时。
     */
    if (tmr->state == TIMER_RUNNING || tmr->state == TIMER_FIRED) {
        slist_del(&tmr->node);
        slist_init(&tmr->node);
    }

    tmr->expiry_ns = time_now_ns() + timeout_ns;
    tmr->period_ns = 0;
    tmr->state     = TIMER_RUNNING;

    timer_insert_sorted(tmr);

    cpulock_set(status);

    /*
     * 新定时器可能早于 SysTick 当前编程的 one-shot 到期时间，
     * 通知 systick 重新计算并可能提前唤醒。
     */
    systick_reprogram();
}

/**
 * @brief 启动周期定时器
 */
void timer_start_periodic(timer_t *tmr, uint64_t period_ns)
{
    mword_t status;

    status = cpulock_lock();

    if (tmr->state == TIMER_RUNNING || tmr->state == TIMER_FIRED) {
        slist_del(&tmr->node);
        slist_init(&tmr->node);
    }

    tmr->expiry_ns = time_now_ns() + period_ns;
    tmr->period_ns = period_ns;
    tmr->state     = TIMER_RUNNING;

    timer_insert_sorted(tmr);

    cpulock_set(status);

    systick_reprogram();
}

/**
 * @brief 停止定时器
 */
void timer_stop(timer_t *tmr)
{
    mword_t status;

    status = cpulock_lock();

    if (tmr->state == TIMER_RUNNING || tmr->state == TIMER_FIRED) {
        slist_del(&tmr->node);
        slist_init(&tmr->node);
    }
    tmr->state = TIMER_STOPPED;

    cpulock_set(status);
}

/* ================================================================
 * 内部接口（由 SysTick ISR 调用，已在关中断环境）
 * ================================================================ */

/**
 * @brief 处理所有到期的定时器
 *
 * 从链表头部开始遍历，因为链表按 expiry_ns 升序排列，
 * 遇到第一个未到期的即可停止。
 *
 * @param now_ns 当前绝对时间（ns）
 */
void timer_process_expired(uint64_t now_ns)
{
    timer_t *tmr;

    while (!slist_is_empty(&timer_list))
    {
        tmr = container_of(slist_first(&timer_list), timer_t, node);

        /*
         * 使用有符号比较以正确处理 64-bit 回绕。
         * expiry_ns 在 now_ns "之后" → 未到期。
         */
        if ((int64_t)(tmr->expiry_ns - now_ns) > 0) {
            /* 链表有序，后续也都未到期 */
            break;
        }

        /* 从链表中移除 */
        slist_del(&tmr->node);
        slist_init(&tmr->node);

        if (tmr->period_ns > 0) {
            /*
             * 周期定时器: 重装载。
             * 使用 expiry_ns += period_ns 防止长期漂移。
             * 若回调耗时超过一个周期，跳到 now_ns + period_ns。
             */
            tmr->expiry_ns += tmr->period_ns;
            if ((int64_t)(tmr->expiry_ns - now_ns) <= 0) {
                tmr->expiry_ns = now_ns + tmr->period_ns;
            }
            timer_insert_sorted(tmr);
        } else {
            /* 单次定时器: 标记停止 */
            tmr->state = TIMER_STOPPED;
        }

        /* 执行回调 */
        if (tmr->callback) {
            tmr->state = TIMER_FIRED;
            tmr->callback(tmr, tmr->arg);

            /*
             * 回调中可能调用了 timer_start() 重装定时器
             * 或 timer_stop() 停止定时器。
             * 若回调未改变状态（仍为 TIMER_FIRED），恢复正确状态。
             */
            if (tmr->state == TIMER_FIRED) {
                tmr->state = (tmr->period_ns > 0) ? TIMER_RUNNING
                                                  : TIMER_STOPPED;
            }
        }

        /*
         * 刷新 now_ns，确保回调中 timer_start(..., 0) 加入的
         * 零超时定时器能在本轮 while 循环中立即被处理。
         * 在真实硬件上，time_now_ns() 会随 CPU 周期递增，
         * 零超时定时器的 expiry_ns ≤ 刷新后的 now_ns。
         */
        now_ns = time_now_ns();
    }
}

/**
 * @brief 获取下一个定时器的到期时间
 */
uint64_t timer_next_expiry_ns(void)
{
    timer_t *first;

    if (slist_is_empty(&timer_list)) {
        return 0;
    }
    first = container_of(slist_first(&timer_list), timer_t, node);
    return first->expiry_ns;
}
