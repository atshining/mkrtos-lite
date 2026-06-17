/**
 * @file systick.c
 * @author ATShining (1358745329@qq.com)
 * @brief SysTick 高精度时间基准 & full tickless (dynamic tick) 支持
 * @version 0.4
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 */

#include <arch.h>
#include <thread.h>
#include <timer.h>
#include <scheduler.h>
#include <cpulock.h>
#include <asm/sys.h>

/*
 * 定点数移位位数。
 * SHIFT=22: 1000 * 4,194,304 = 4,194,304,000 < 4,294,967,296 ✓
 */
#define TIME_FP_SHIFT 22

static uint64_t __attribute__((aligned(8))) g_time_ns;
static uint32_t g_tick_period_ns;
static uint32_t g_systick_periodic_load;

static uint32_t g_cycles_to_ns_fp;
static uint32_t g_ns_to_cycles_fp;
static uint32_t g_ns_to_tick_mult;

#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
static uint64_t g_systick_armed_ns;
/*
 * g_time_ns 最近一次更新时 SysTick->LOAD 的快照。
 * time_now_ns() 用 (g_last_reload - SysTick->VAL) 计算
 * 亚 tick 时间，不受后续 one-shot 重编程影响。
 */
static uint32_t g_last_reload;
#endif

static umword_t sys_tick_cnt;

/* ================================================================
 * 内联转换
 * ================================================================ */

static inline uint64_t cycles_to_ns(uint32_t cycles)
{
    return ((uint64_t)cycles * g_cycles_to_ns_fp) >> TIME_FP_SHIFT;
}

static inline uint64_t ns_to_cycles(uint64_t delta_ns)
{
    return (delta_ns * g_ns_to_cycles_fp) >> TIME_FP_SHIFT;
}

static inline umword_t ns_to_ticks(uint64_t ns)
{
    /*
     * 加 2^31 做四舍五入，防止持续截断导致 sys_tick_cnt 累进偏小。
     * full-tickless 模式下每个 one-shot ISR 单独计算 elapsed_ticks，
     * 若每次均向下截断，N 次 ISR 可累积 N-1 个 tick 的误差，
     * 导致 schedule_timeout 返回非零、延迟工作判断过早。
     */
    return (umword_t)(((ns * g_ns_to_tick_mult) + (1ULL << 31)) >> 32);
}

/* ================================================================
 * 公共 API
 * ================================================================ */

umword_t sys_tick_cnt_get(void)
{
    return sys_tick_cnt;
}

void time_advance_to(uint64_t target_ns)
{
    if (target_ns > g_time_ns) {
        g_time_ns = target_ns;
#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
        /*
         * 彻底停掉 SysTick：测试模拟不需要硬件中断
         * 干扰 timer_process_expired 的确定性行为。
         * time_now_ns() 在 ENABLE=0 时直接返回 g_time_ns。
         *
         * 必须同步清零 g_systick_armed_ns：否则之后
         * systick_reprogram 的条件 (g_systick_armed_ns == 0)
         * 永远不满足，新定时器无法重新武装 SysTick。
         */
        SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;
        NVIC_ClearPendingIRQ(SysTick_IRQn);
        g_systick_armed_ns = 0;
#else
        SysTick->VAL = g_systick_periodic_load;
#endif
    }
}

/**
 * @brief 将 g_time_ns / sys_tick_cnt 重新同步到硬件 DWT 周期计数器
 *
 * 在测试中 time_advance_to() 会大幅推进 g_time_ns 以模拟定时器超时，
 * 之后需调用本函数以恢复与硬件的真实时间关联。
 * 假设 DWT_CYCCNT 自启动后未回绕（< ~35 秒 @ 120 MHz）。
 */
void time_reset_ns(void)
{
#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
    /*
     * 仅清零 armed 状态，不修改 g_time_ns / sys_tick_cnt。
     * time_advance_to() 已负责清零 g_systick_armed_ns，
     * 此处作为防御性补充。
     */
    g_systick_armed_ns = 0;
#endif
}

/**
 * @brief 查询 SysTick 是否已武装（正在倒计数）
 *
 * 在 idle 线程中用于判断能否安全进入 WFI：
 * SysTick 武装 = 有未到期定时器或时间片事件，
 * WFI 会停掉 HCLK → SysTick 冻结 → 事件永远不触发。
 */
bool_t systick_is_armed(void)
{
#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
    return (SysTick->CTRL & SysTick_CTRL_ENABLE_Msk) != 0;
#else
    return FALSE;
#endif
}

void time_init_ns(void)
{
    uint32_t sys_clk = arch_get_sys_clk();
    uint32_t mhz = sys_clk / 1000000U;

    g_tick_period_ns = 1000000000UL / CONFIG_SYS_SCHE_HZ;
    g_systick_periodic_load = sys_clk / CONFIG_SYS_SCHE_HZ;
    g_time_ns = 0;

    g_cycles_to_ns_fp = (uint32_t)((1000UL << TIME_FP_SHIFT) / mhz);
    g_ns_to_cycles_fp = (uint32_t)((mhz << TIME_FP_SHIFT) / 1000U);
    /*
     * ns_to_ticks 的定点乘数，ceil(2^32 / tick_period_ns)。
     * floor(2^32 / T) + 1 等价于 ceil 且仅用 32-bit 除法
     * （实际 T 永远不能整除 2^32-1，不会多算）。
     */
    g_ns_to_tick_mult  = 0xFFFFFFFFUL / g_tick_period_ns + 1;

#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
    g_systick_armed_ns = 0;
    /* 初始用常量 LOAD，直到第一次 systick_arm 更新 */
    g_last_reload = g_systick_periodic_load;
#endif
}

uint64_t time_now_ns(void)
{
    mword_t status;
    uint64_t ns;
    uint32_t val;
    uint32_t reload;

    status = cpulock_lock();
    ns = g_time_ns;

#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
    if (!(SysTick->CTRL & SysTick_CTRL_ENABLE_Msk)) {
        cpulock_set(status);
        return ns;
    }

    val    = SysTick->VAL;
    reload = g_last_reload;

    if (SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) {
        /*
         * COUNTFLAG 置位后 VAL 已 auto-reload 并开始新周期倒数，
         * 需同时计入完整周期 (reload + 1) 和新周期已过部分 (reload - val)。
         */
        ns += cycles_to_ns(reload + 1 + (reload - val));
        cpulock_set(status);
        return ns;
    }

    cpulock_set(status);
    ns += cycles_to_ns(reload - val);
    return ns;
#else
    val    = SysTick->VAL;
    reload = g_systick_periodic_load;

    if (SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) {
        /*
         * 同 full tickless 路径：COUNTFLAG 置位后需计入
         * 完整周期和新周期已过部分。
         */
        ns += cycles_to_ns(reload + 1 + (reload - val));
        cpulock_set(status);
        return ns;
    }

    cpulock_set(status);
    ns += cycles_to_ns(reload - val);
    return ns;
#endif
}

/* ================================================================
 * Full Tickless (CONFIG_NO_HZ_IDLE=y)
 * ================================================================ */

#if IS_ENABLED(CONFIG_NO_HZ_IDLE)

static uint64_t next_event_ns(uint64_t now_ns)
{
    uint64_t timer_expiry = timer_next_expiry_ns();
    uint64_t thread_expiry_ns = 0;
    uint64_t earliest;
    umword_t next_tick = thread_timeout_next_tick();

    if (next_tick != 0)
        thread_expiry_ns = (uint64_t)next_tick * g_tick_period_ns;

    /* 取定时器与线程超时中最早者 */
    if (timer_expiry == 0)
        earliest = thread_expiry_ns;
    else if (thread_expiry_ns == 0)
        earliest = timer_expiry;
    else
        earliest = (timer_expiry < thread_expiry_ns) ? timer_expiry
                                                      : thread_expiry_ns;

#if CONFIG_TIME_SLICE_TICKS > 0
    /*
     * 时间片到期检查：若当前线程同优先级存在多个就绪线程，
     * 将时间片到期作为一个虚拟事件参与比较，
     * 确保 SysTick 在时间片耗尽时触发重调度。
     *
     * 必须使用 cur_sche->prio 而非 max_prio：
     * 当前线程挂起后 max_prio 可能已降至其他值，
     * 此时时间片应检查当前线程所在的优先级链表。
     *
     * 使用调用者传入的 now_ns 避免与 systick_arm 之间的时间漂移。
     */
    {
        scheduler_t *sche = scheduler_get_current();
        slist_head_t *prio_head;

        if (!sche->cur_sche)
            goto skip_timeslice;

        prio_head = &sche->prio_list[sche->cur_sche->prio];

        if (!slist_is_empty(prio_head) &&
            slist_first(prio_head)->next != prio_head)
        {
            umword_t now_tick = sys_tick_cnt_get();
            umword_t elapsed = now_tick - sche->last_schedule_tick;

            if (elapsed < CONFIG_TIME_SLICE_TICKS)
            {
                umword_t ticks_remaining =
                    CONFIG_TIME_SLICE_TICKS - elapsed;
                uint64_t slice_expiry_ns =
                    now_ns +
                    (uint64_t)ticks_remaining * g_tick_period_ns;

                if (earliest == 0 || slice_expiry_ns < earliest)
                    earliest = slice_expiry_ns;
            }
        }
    }
skip_timeslice:
#endif

    return earliest;
}

static void systick_arm(uint64_t expiry_ns, uint64_t now_ns)
{
    int64_t delta_ns;

    /*
     * 吸收亚 tick 时间进 g_time_ns，并记录此刻的 LOAD。
     * 后续 time_now_ns() 用 g_last_reload 计算亚 tick 增量，
     * 不受本次重编程影响。
     */
    g_time_ns     = now_ns;
    g_last_reload = SysTick->LOAD;

    NVIC_ClearPendingIRQ(SysTick_IRQn);

    if (expiry_ns <= now_ns) {
        SysTick->LOAD = 2;
        SysTick->VAL  = 0;
        SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk;
        g_systick_armed_ns = now_ns;
        g_last_reload = SysTick->LOAD;
        return;
    }

    delta_ns = (int64_t)(expiry_ns - now_ns);
    uint64_t delta_cycles = ns_to_cycles((uint64_t)delta_ns);
    if (delta_cycles > 0xFFFFFFULL) delta_cycles = 0xFFFFFFULL;
    if (delta_cycles < 2)           delta_cycles = 2;

    SysTick->LOAD = (uint32_t)delta_cycles;
    SysTick->VAL  = 0;
    SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk;
    g_systick_armed_ns = expiry_ns;
    g_last_reload = SysTick->LOAD;
}

static void systick_program_next(uint64_t now_ns)
{
    uint64_t next_ns = next_event_ns(now_ns);
    if (next_ns == 0) {
        SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;
        g_systick_armed_ns = 0;
        return;
    }
    systick_arm(next_ns, now_ns);
}

void systick_reprogram(void)
{
    mword_t status;
    uint64_t now_ns, next_ns;

    status = cpulock_lock();
    now_ns = time_now_ns();
    next_ns = next_event_ns(now_ns);

    if (next_ns == 0) {
        SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;
        g_systick_armed_ns = 0;
        cpulock_set(status);
        return;
    }

    /*
     * 仅在以下情况重新编程 SysTick：
     * 1. 首次武装（g_systick_armed_ns == 0）
     * 2. 新事件早于当前 armed 时间
     * 3. 当前 armed 时间已过期（防御 stale 值）
     *
     * 情况 3 处理 timer_stop/wake_up 提前取消定时器后
     * g_systick_armed_ns 残留、新定时器到期更晚的场景。
     */
    if (g_systick_armed_ns == 0 ||
        next_ns < g_systick_armed_ns ||
        (int64_t)(g_systick_armed_ns - now_ns) <= 0) {
        SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;
        systick_arm(next_ns, now_ns);
    }

    cpulock_set(status);
}

#else
void systick_reprogram(void) { }
#endif /* CONFIG_NO_HZ_IDLE */

/* ================================================================
 * SysTick ISR
 * ================================================================ */

void SysTick_Handler(void)
{
    (void)SysTick->CTRL;  /* 清零 COUNTFLAG */

#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
    /*
     * 快照 g_last_reload：高优先级 ISR 可能在 SysTick 关闭后
     * 通过 systick_reprogram() → systick_arm() 覆盖该值。
     * 本地副本保证 elapsed_c 对应本次实际到期的 one-shot 周期。
     */
    uint32_t last_reload = g_last_reload;
    SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;

    uint32_t elapsed_c = last_reload + 1;
    uint64_t elapsed_ns = cycles_to_ns(elapsed_c);
    g_time_ns += elapsed_ns;
    sys_tick_cnt += ns_to_ticks(elapsed_ns);

    g_systick_armed_ns = 0;
#else
    g_time_ns += g_tick_period_ns;
    sys_tick_cnt++;
#endif

    /*
     * 收集所有子系统的调度需求，ISR 末尾统一切换。
     * thread_timeout_check / timer_process_expired 返回 TRUE
     * 表示内部有更高优先级线程被唤醒，需要重新调度。
     */
    bool_t need_sched;
    need_sched  = thread_timeout_check();
#if IS_ENABLED(CONFIG_HIGH_RES_TIMER)
    need_sched |= timer_process_expired(g_time_ns);
#endif
#if CONFIG_TIME_SLICE_TICKS > 0
    need_sched |= scheduler_timeslice_expired();
#endif

#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
    systick_program_next(g_time_ns);
#endif

    if (need_sched)
        thread_schedule();
}
