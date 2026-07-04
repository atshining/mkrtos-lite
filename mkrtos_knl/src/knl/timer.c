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
#include <printk.h>

/*
 * 编译期强制验证 mk_timer_t 的对齐要求大于等于 8 字节，
 * 确保在 timer_insert_sorted 等函数中对 expiry_ns / period_ns
 * 的 64 位访问（编译器可能生成 LDRD 指令）不会因未对齐而触发 UsageFault。
 * 若此行编译失败，请检查 mk_timer_t 的 __attribute__((aligned(8))) 是否被误移除。
 */
_Static_assert(_Alignof(mk_timer_t) >= 8,
               "mk_timer_t requires 8-byte alignment for LDRD safety");

/* ================================================================
 * 全局定时器链表（按 expiry_ns 升序排列）
 * ================================================================ */

static mk_slist_head_t timer_list;

/* ================================================================
 * 内部辅助函数
 * ================================================================ */

/**
 * @brief 将定时器按 expiry_ns 升序插入链表
 *
 * 空链表场景为高频路径（首个定时器插入），单独处理以：
 * 1. 跳过 mk_slist_foreach 在空链表上的迭代器初始化开销
 * 2. 避免 slist_entry(head, mk_timer_t, node) 在非嵌入 mk_timer_t 的
 *    mk_slist_head_t 上的指针运算（虽因 &(pos)->member 运算自抵消
 *    而在实践中安全，但严格来说未定义行为）
 */
static void timer_insert_sorted(mk_timer_t *tmr)
{
    mk_timer_t *entry;

    if (mk_slist_is_empty(&timer_list)) {
        mk_slist_add_append(&timer_list, &tmr->node);
        return;
    }

    mk_slist_foreach(entry, &timer_list, node)
    {
        if (tmr->expiry_ns < entry->expiry_ns)
        {
            mk_slist_add(entry->node.prev, &tmr->node);
            return;
        }
    }
    /* 未找到更大的，追加到末尾 */
    mk_slist_add_append(&timer_list, &tmr->node);
}

/* ================================================================
 * 公共 API
 * ================================================================ */

/**
 * @brief 初始化定时器子系统
 */
void mk_timer_subsys_init(void)
{
    mk_slist_init(&timer_list);
}
MK_INIT_KOBJ(mk_timer_subsys_init);

/**
 * @brief 重置定时器子系统 — 强制停止所有定时器
 *
 * @warning 仅在确认**无线程因 mk_schedule_timeout 挂起**时调用！
 *          若线程的 sleep_timer 在链表中，此操作将导致该线程永远无法被唤醒。
 *          当前仅在测试框架中（timer 套件结束后，所有测试线程已退出时）使用。
 */
void mk_timer_subsys_reset(void)
{
    mword_t status = mk_cpulock_lock();

#if IS_ENABLED(CONFIG_DEBUG)
    {
        int count = 0;
        mk_timer_t *t;
        mk_slist_foreach(t, &timer_list, node) { count++; }
        if (count > 0)
            mk_printk("mk_timer_subsys_reset: force-stopping %d leftover timers\n", count);
    }
#endif

    while (!mk_slist_is_empty(&timer_list))
    {
        mk_timer_t *tmr;

        tmr = container_of(mk_slist_first(&timer_list), mk_timer_t, node);
        mk_slist_del(&tmr->node);
        mk_slist_init(&tmr->node);
        tmr->state = MK_TIMER_STOPPED;
    }

    mk_cpulock_set(status);
}

/**
 * @brief 初始化定时器对象
 */
void mk_timer_init(mk_timer_t *tmr, mk_timer_callback_t callback, void *arg)
{
    mk_slist_init(&tmr->node);
    tmr->expiry_ns = 0;
    tmr->period_ns = 0;
    tmr->callback  = callback;
    tmr->arg       = arg;
    tmr->state     = MK_TIMER_STOPPED;
}

/**
 * @brief 启动单次定时器
 */
void mk_timer_start(mk_timer_t *tmr, uint64_t timeout_ns)
{
    mword_t status;

    status = mk_cpulock_lock();

    /*
     * 若已在运行或正在回调中（MK_TIMER_FIRED），先从链表中移除。
     * MK_TIMER_FIRED 出现在 process_expired 回调内部修改定时器时。
     */
    if (tmr->state == MK_TIMER_RUNNING || tmr->state == MK_TIMER_FIRED) {
        mk_slist_del(&tmr->node);
        mk_slist_init(&tmr->node);
    }

    tmr->expiry_ns = mk_time_now_ns() + timeout_ns;
    tmr->period_ns = 0;
    tmr->state     = MK_TIMER_RUNNING;

    timer_insert_sorted(tmr);

    /*
     * 新定时器可能早于 SysTick 当前编程的 one-shot 到期时间，
     * 通知 systick 重新计算并可能提前唤醒。
     * 在锁内调用保证 timer 插入链表与 SysTick 重编程为原子操作。
     */
    mk_systick_reprogram();

    mk_cpulock_set(status);
}

/**
 * @brief 启动周期定时器
 */
void mk_timer_start_periodic(mk_timer_t *tmr, uint64_t period_ns)
{
    mword_t status;

    status = mk_cpulock_lock();

    if (tmr->state == MK_TIMER_RUNNING || tmr->state == MK_TIMER_FIRED) {
        mk_slist_del(&tmr->node);
        mk_slist_init(&tmr->node);
    }

    tmr->expiry_ns = mk_time_now_ns() + period_ns;
    tmr->period_ns = period_ns;
    tmr->state     = MK_TIMER_RUNNING;

    timer_insert_sorted(tmr);

    mk_systick_reprogram();

    mk_cpulock_set(status);
}

/**
 * @brief 停止定时器
 */
void mk_timer_stop(mk_timer_t *tmr)
{
    mword_t status;
    bool_t was_running;

    status = mk_cpulock_lock();

    was_running = (tmr->state == MK_TIMER_RUNNING || tmr->state == MK_TIMER_FIRED);
    if (was_running) {
        mk_slist_del(&tmr->node);
        mk_slist_init(&tmr->node);
    }
    tmr->state = MK_TIMER_STOPPED;

    /*
     * 仅在定时器确实在链表中时才重编程 SysTick，
     * 避免对已停止的定时器进行无意义的硬件操作。
     */
    if (was_running)
        mk_systick_reprogram();

    mk_cpulock_set(status);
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
/*
 * 单次 mk_timer_process_expired 调用的最大迭代次数。
 * 防御回调中 mk_timer_start(self, 0) 等无条件重入形成的无限循环。
 * 正常场景下（即使有链式触发）迭代数远小于此值。
 */
#define TIMER_MAX_LOOP_ITERATIONS 1024

bool_t mk_timer_process_expired(uint64_t now_ns)
{
    mk_timer_t *tmr;
    bool_t need_sched = FALSE;
    int loop_guard = 0;

    while (!mk_slist_is_empty(&timer_list))
    {
        if (++loop_guard > TIMER_MAX_LOOP_ITERATIONS) {
            /* 防御性上限：同一 ISR 调用中处理过多定时器，强制退出 */
            break;
        }
        tmr = container_of(mk_slist_first(&timer_list), mk_timer_t, node);

        /*
         * 使用有符号比较以正确处理 64-bit 回绕。
         * expiry_ns 在 now_ns "之后" → 未到期。
         */
        if ((int64_t)(tmr->expiry_ns - now_ns) > 0) {
            /* 链表有序，后续也都未到期 */
            break;
        }

        /* 从链表中移除 */
        mk_slist_del(&tmr->node);
        mk_slist_init(&tmr->node);

        /* 保存回调前状态，用于回调后判断是否需要重装 */
        uint64_t period     = tmr->period_ns;
        uint64_t old_expiry = tmr->expiry_ns;

        if (period == 0) {
            /* 单次定时器: 标记停止 */
            tmr->state = MK_TIMER_STOPPED;
        }

        /* 执行回调 */
        if (tmr->callback) {
            tmr->state = MK_TIMER_FIRED;
            need_sched |= tmr->callback(tmr, tmr->arg);

            /*
             * 回调中可能调用了 mk_timer_start() 重装定时器
             * 或 mk_timer_stop() 停止定时器。
             * 仅当状态仍为 MK_TIMER_FIRED（回调未修改）时由本函数处理后续。
             */
            if (tmr->state == MK_TIMER_FIRED) {
                if (period > 0) {
                    /*
                     * 周期定时器：在回调之后重装而非之前，使用
                     * 刷新后的 now_ns 做 catch-up 检查，杜绝同一
                     * ISR 调用中重复触发（回调耗时 ≥ 周期时）。
                     */
                    tmr->expiry_ns = old_expiry + period;
                    now_ns = mk_time_now_ns();
                    if ((int64_t)(tmr->expiry_ns - now_ns) <= 0)
                        tmr->expiry_ns = now_ns + period;
                    timer_insert_sorted(tmr);
                    tmr->state = MK_TIMER_RUNNING;
                } else {
                    tmr->state = MK_TIMER_STOPPED;
                }
            }
            /* 否则：回调已通过 mk_timer_start / mk_timer_stop 设置正确状态 */
        } else {
            /* 无回调的周期定时器：直接重装 */
            if (period > 0) {
                tmr->expiry_ns = old_expiry + period;
                timer_insert_sorted(tmr);
                tmr->state = MK_TIMER_RUNNING;
            }
        }

        /*
         * 刷新 now_ns，确保回调中 mk_timer_start(..., 0) 加入的
         * 零超时定时器能在本轮 while 循环中立即被处理。
         * 在真实硬件上，mk_time_now_ns() 会随 CPU 周期递增，
         * 零超时定时器的 expiry_ns ≤ 刷新后的 now_ns。
         */
        now_ns = mk_time_now_ns();
    }

    return need_sched;
}

/**
 * @brief 获取下一个定时器的到期时间
 */
uint64_t mk_timer_next_expiry_ns(void)
{
    mk_timer_t *first;

    if (mk_slist_is_empty(&timer_list)) {
        return 0;
    }
    first = container_of(mk_slist_first(&timer_list), mk_timer_t, node);
    return first->expiry_ns;
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_timer_init);
MK_EXPORT_SYMBOL(mk_timer_start);
MK_EXPORT_SYMBOL(mk_timer_stop);
MK_EXPORT_SYMBOL(mk_timer_start_periodic);
