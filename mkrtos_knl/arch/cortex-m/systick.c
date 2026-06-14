/**
 * @file systick.c
 * @author ATShining (1358745329@qq.com)
 * @brief SysTick 高精度时间基准 & nohz (tickless) 支持
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 所有 64-bit 时间转换使用预计算的定点数乘法代替运行时除法，
 * 以避免 __aeabi_uldivmod 依赖（项目使用 -nostdlib）。
 */

#include <arch.h>
#include <thread.h>
#include <timer.h>
#include <scheduler.h>
#include <cpulock.h>
#include <asm/sys.h>

/* ================================================================
 * 高精度时间基准 (64-bit nanosecond counter)
 *
 * 使用定点数乘法代替 64-bit 除法：
 *   cycles → ns:  ns  = (cycles * g_cycles_to_ns_fp)     >> TIME_FP_SHIFT
 *   ns → cycles:   cyc = (ns     * g_ns_to_cycles_fp)     >> TIME_FP_SHIFT
 *   ns → ticks:    tck = (ns     * g_ns_to_tick_mult)     >> 32
 *
 * 所有转换常量在 time_init_ns() 中预计算，全部 32-bit 除法（避免
 * __aeabi_uldivmod 调用）。SHIFT=22 保证 1000<<22 和 mhz<<22 均在
 * 32-bit 范围内，同时提供 < 0.01% 的转换误差。
 *
 * 120 MHz 下的验证：
 *   g_cycles_to_ns_fp  = (1000 << 22) / 120 = 34,952,533
 *     → 120000 * 34,952,533 >> 22 = 999,999 ns ≈ 1ms ✓
 *   g_ns_to_cycles_fp  = (120 << 22) / 1000 = 503,316
 *     → 139,810,000 * 503,316 >> 22 = 16,777,207 cycles (exact: 16,777,200)
 * ================================================================ */

/*
 * 定点数移位位数。
 * 必须满足 (1000UL << SHIFT) < 2^32，以保证 32-bit 精度。
 * SHIFT=22: 1000 * 4,194,304 = 4,194,304,000 < 4,294,967,296 ✓
 * SHIFT=23: 1000 * 8,388,608 = 8,388,608,000 > 2^32 ✗
 */
#define TIME_FP_SHIFT 22

static uint64_t __attribute__((aligned(8))) g_time_ns;
static uint32_t g_tick_period_ns;         // 每个周期tick的纳秒数 (1e9 / CONFIG_SYS_SCHE_HZ)
static uint32_t g_systick_periodic_load;  // 周期模式的 LOAD 值

/* 定点数转换常量 (time_init_ns 中计算) */
static uint32_t g_cycles_to_ns_fp;   // = (1e9 << SHIFT) / SystemCoreClock
static uint32_t g_ns_to_cycles_fp;   // = (SystemCoreClock << SHIFT) / 1e9
static uint32_t g_ns_to_tick_mult;   // = (2^32 - 1) / g_tick_period_ns ≈ 2^32 / period

/* nohz (tickless) 相关 */
#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
static bool_t  g_nohz_enabled = TRUE;
static uint32_t g_systick_one_shot_load;
static bool_t  g_systick_one_shot;
#endif

/* 老的粗粒度 tick 计数器 (保持向后兼容) */
static umword_t sys_tick_cnt;

/* ================================================================
 * 内联时间转换辅助（仅在本文件使用，避免除法和 libcall）
 * ================================================================ */

/** cycles → nanoseconds (elapsed 为 32-bit 周期数) */
static inline uint64_t cycles_to_ns(uint32_t cycles)
{
    return ((uint64_t)cycles * g_cycles_to_ns_fp) >> TIME_FP_SHIFT;
}

/** nanoseconds → cycles (delta_ns 在合理范围内不溢出 64-bit) */
static inline uint64_t ns_to_cycles(uint64_t delta_ns)
{
    return (delta_ns * g_ns_to_cycles_fp) >> TIME_FP_SHIFT;
}

/** nanoseconds → 粗粒度 tick 计数 */
static inline umword_t ns_to_ticks(uint64_t ns)
{
    return (umword_t)((ns * g_ns_to_tick_mult) >> 32);
}

/* ================================================================
 * 公共 API
 * ================================================================ */

umword_t sys_tick_cnt_get(void)
{
    return sys_tick_cnt;
}

/**
 * @brief 将时间基准推进到指定值（仅向前，用于测试模拟）
 *
 * 模拟 ISR 中先更新 g_time_ns 再调用 timer_process_expired 的行为。
 * 仅当目标时间大于当前时间时才推进，确保单调性。
 *
 * 将 SysTick->VAL 置为 g_systick_periodic_load，使
 * time_now_ns() 中 cycles_to_ns(reload - val) 项归零。
 * 写入 VAL 同时硬件清零 COUNTFLAG。
 */
void time_advance_to(uint64_t target_ns)
{
    if (target_ns > g_time_ns) {
        g_time_ns = target_ns;
        SysTick->VAL = g_systick_periodic_load;
    }
}

/**
 * @brief 初始化高精度时间基准
 *        在 SysTick_Config() 之后调用
 */
void time_init_ns(void)
{
    uint32_t sys_clk = arch_get_sys_clk();
    uint32_t mhz = sys_clk / 1000000U;

    g_tick_period_ns = 1000000000UL / CONFIG_SYS_SCHE_HZ;
    g_systick_periodic_load = sys_clk / CONFIG_SYS_SCHE_HZ;
    g_time_ns = 0;

    /*
     * 预计算定点数转换常量，全部使用 32-bit 除法（避免 __aeabi_uldivmod）。
     *
     * SHIFT=22 保证 1000 << 22 和 mhz << 22 均在 32-bit 范围内。
     *
     * ns_per_cycle = 1e9 / sysclk = 1000 / mhz
     *   g_cycles_to_ns_fp = (1000 << 22) / mhz
     *
     * cycles_per_ns = sysclk / 1e9 = mhz / 1000
     *   g_ns_to_cycles_fp = (mhz << 22) / 1000
     */
    g_cycles_to_ns_fp = (uint32_t)((1000UL << TIME_FP_SHIFT) / mhz);
    g_ns_to_cycles_fp = (uint32_t)((mhz << TIME_FP_SHIFT) / 1000U);
    /* 用 (2^32 - 1) 代替 2^32 避免 64-bit 常量；舍入误差 < 1/4294 ≈ 0.02% */
    g_ns_to_tick_mult  = 0xFFFFFFFFUL / g_tick_period_ns;

#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
    g_systick_one_shot = FALSE;
    g_systick_one_shot_load = 0;
#endif
}

/**
 * @brief 获取当前单调时间（纳秒精度）
 *
 * 通过关中断确保 g_time_ns 和 SysTick->VAL 的原子读取，
 * 并使用 COUNTFLAG 检测临界区外已发生的回绕并补偿。
 * SysTick ISR 中会清零 COUNTFLAG，避免标志残留导致重复补偿。
 *
 * @return 系统启动以来的纳秒数
 */
uint64_t time_now_ns(void)
{
    mword_t status;
    uint64_t ns;
    uint32_t val;
    uint32_t reload;

    status = cpulock_lock();

    ns = g_time_ns;
    val = SysTick->VAL;

#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
    reload = g_systick_one_shot ? g_systick_one_shot_load
                                : g_systick_periodic_load;
#else
    reload = g_systick_periodic_load;
#endif

    /*
     * COUNTFLAG 由硬件在计数器到达 0 时置位，由读取 CTRL 清零。
     * SysTick ISR 会在入口处读取 CTRL 清零此标志，因此若此处仍
     * 置位，说明 ISR 尚未处理此次回绕，需手动补偿。
     */
    if (SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) {
        ns += g_tick_period_ns;
        val = reload;
    }

    cpulock_set(status);

    /* 加上当前 tick 周期内已流逝的部分 */
    ns += cycles_to_ns(reload - val);
    return ns;
}

/* ================================================================
 * nohz (Tickless Idle) 支持
 * ================================================================ */

#if IS_ENABLED(CONFIG_NO_HZ_IDLE)

/**
 * @brief 计算下一个超时到期时间（合并软件定时器和线程超时）
 *
 * @return 绝对到期时间（ns），0 表示无任何超时
 */
static uint64_t nohz_next_expiry_ns(void)
{
    uint64_t timer_expiry = timer_next_expiry_ns();
    uint64_t thread_expiry_ns = 0;

    umword_t next_tick = thread_timeout_next_tick();
    if (next_tick != 0) {
        thread_expiry_ns = (uint64_t)next_tick * g_tick_period_ns;
    }

    if (timer_expiry == 0) return thread_expiry_ns;
    if (thread_expiry_ns == 0) return timer_expiry;
    return (timer_expiry < thread_expiry_ns) ? timer_expiry : thread_expiry_ns;
}

/**
 * @brief 在空闲循环中调用，进入 nohz (one-shot) 模式
 */
void nohz_prepare_idle(void)
{
    if (!g_nohz_enabled) return;

    mword_t status = cpulock_lock();

    scheduler_t *sc = scheduler_get_current();
    if (sc->max_prio > 0) {
        cpulock_set(status);
        return;
    }

    /* 读当前时间（嵌套 cpulock 安全） */
    uint64_t now_ns = time_now_ns();

    uint64_t next_expiry = nohz_next_expiry_ns();

    if (next_expiry == 0 || next_expiry <= now_ns) {
        cpulock_set(status);
        return;
    }

    uint64_t delta_ns = next_expiry - now_ns;

    /* ns → cycles（定点数乘法，无除法） */
    uint64_t delta_cycles = ns_to_cycles(delta_ns);

    /* 钳制到 24-bit SysTick 上限 */
    if (delta_cycles > 0xFFFFFFULL) {
        delta_cycles = 0xFFFFFFULL;
    }
    if (delta_cycles < 2) {
        delta_cycles = 2;
    }

    g_systick_one_shot_load = (uint32_t)delta_cycles;
    g_systick_one_shot = TRUE;

    SysTick->LOAD = (uint32_t)delta_cycles;
    SysTick->VAL  = 0;
    SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk;

    cpulock_set(status);
}

/**
 * @brief 在 WFI 返回后调用，恢复周期模式
 */
void nohz_resume_idle(void)
{
    if (!g_nohz_enabled) return;
    if (!g_systick_one_shot) return;

    uint32_t ctrl = SysTick->CTRL;

    if (!(ctrl & SysTick_CTRL_COUNTFLAG_Msk)) {
        /* 外部 IRQ 唤醒，计数器仍在运行：累加部分时间 */
        uint32_t elapsed = g_systick_one_shot_load - SysTick->VAL;
        uint64_t elapsed_ns = cycles_to_ns(elapsed);
        g_time_ns += elapsed_ns;
        sys_tick_cnt += ns_to_ticks(elapsed_ns);
    }

    /* 恢复周期模式 */
    SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;
    SysTick->LOAD = g_systick_periodic_load;
    SysTick->VAL  = 0;
    SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk;
    g_systick_one_shot = FALSE;
}

#endif /* CONFIG_NO_HZ_IDLE */

/*
 * 当 CONFIG_NO_HZ_IDLE 未启用时，提供空桩实现
 */
#if !IS_ENABLED(CONFIG_NO_HZ_IDLE)
void nohz_prepare_idle(void) { }
void nohz_resume_idle(void) { }
#endif

/* ================================================================
 * SysTick 中断处理 (dual-mode: periodic / one-shot)
 * ================================================================ */

void SysTick_Handler(void)
{
    /*
     * 读取 CTRL 以清零 COUNTFLAG。
     * time_now_ns() 依赖此标志判断 ISR 是否已处理此次回绕，
     * 因此 ISR 必须在更新 g_time_ns 后清零此标志。
     */
    (void)SysTick->CTRL;

#if IS_ENABLED(CONFIG_NO_HZ_IDLE)
    if (g_systick_one_shot) {
        /* 停止计数器防止自动重装载 */
        SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;

        /*
         * 累加 one-shot 时间。LOAD+1 因 SysTick 计数 LOAD→0（N+1 周期）。
         * 使用定点数乘法代替 64-bit 除法。
         */
        uint64_t elapsed_ns = cycles_to_ns(g_systick_one_shot_load + 1);
        g_time_ns += elapsed_ns;
        sys_tick_cnt += ns_to_ticks(elapsed_ns);

        /* 恢复周期模式 */
        SysTick->LOAD = g_systick_periodic_load;
        SysTick->VAL  = 0;
        SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk;
        g_systick_one_shot = FALSE;
    } else
#endif
    {
        /* 周期模式: 固定 tick 累加 */
        g_time_ns += g_tick_period_ns;
        sys_tick_cnt++;
    }

    bool_t need_sched;

    need_sched = thread_timeout_check();
#if IS_ENABLED(CONFIG_HIGH_RES_TIMER)
    timer_process_expired(g_time_ns);
#endif
    if (need_sched)
    {
        thread_schedule();
    }
}
