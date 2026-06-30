/**
 * @file test_systick.c
 * @brief SysTick ISR (SysTick_Handler) 单元测试
 *
 * 测试覆盖：
 * - ISR 计数器递增 (g_isr_count)
 * - 时间推进 (g_time_ns via mk_time_now_ns)
 * - 系统滴答计数推进 (sys_tick_cnt via mk_sys_tick_cnt_get)
 * - 定时器到期处理 (mk_timer_process_expired 集成)
 * - SysTick 武装状态 (mk_systick_is_armed)
 * - 无定时器时的安全性
 * - 多次连续调用
 * - 时间单调性
 * - 定时器链表完整性
 */

#include <test.h>
#include <timer.h>
#include <cpulock.h>
#include <arch.h>

/* SysTick_Handler 在 systick.c 中定义，无公开头文件声明 */
extern void SysTick_Handler(void);

/* ================================================================
 * 测试辅助
 * ================================================================ */

/** 定时器回调计数 */
static int g_systick_cb_count;

/** 标准回调 — 递增计数，不触发调度 */
static bool_t systick_test_cb(mk_timer_t *tmr, void *arg)
{
    g_systick_cb_count++;
    (void)tmr;
    (void)arg;
    return FALSE;
}

/**
 * @brief 测试前清理 — 重置定时器子系统和回调计数
 */
static void systick_test_setup(void)
{
    mk_timer_subsys_reset();
    g_systick_cb_count = 0;
}

/**
 * @brief 测试后清理 — 禁用 SysTick、清除 pending IRQ、重置定时器
 */
static void systick_test_teardown(void)
{
    mk_time_reset_ns();
    mk_timer_subsys_reset();
    g_systick_cb_count = 0;
}

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 验证 SysTick_Handler 递增 g_isr_count
 */
static int test_systick_isr_count_increments(void)
{
    umword_t before, after;

    systick_test_setup();

    mword_t status = mk_cpulock_lock();
    mk_time_advance_to(mk_time_now_ns()); /* 禁用 SysTick，建立基线 */

    before = mk_systick_isr_count();
    SysTick_Handler();
    after = mk_systick_isr_count();

    mk_time_reset_ns();
    mk_cpulock_set(status);

    TEST_ASSERT(after == before + 1, "isr_count should increment by 1");

    systick_test_teardown();
    return 0;
}

/**
 * @brief 验证 SysTick_Handler 推进时间 (mk_time_now_ns 非递减)
 */
static int test_systick_time_non_decreasing(void)
{
    uint64_t t_before, t_after;

    systick_test_setup();

    mword_t status = mk_cpulock_lock();
    mk_time_advance_to(mk_time_now_ns());

    t_before = mk_time_now_ns();
    SysTick_Handler();
    t_after = mk_time_now_ns();

    mk_time_reset_ns();
    mk_cpulock_set(status);

    TEST_ASSERT(t_after >= t_before, "time must be non-decreasing");

    systick_test_teardown();
    return 0;
}

/**
 * @brief 验证 SysTick_Handler 显著推进时间（至少 100ns）
 *
 * NO_HZ_IDLE 路径中 g_time_ns += cycles_to_ns(g_last_reload + 1)。
 * 即使 g_last_reload 为最小值 (g_min_systick_cycles >= 1000)，
 * elapsed_ns 也应远超 100ns。
 */
static int test_systick_time_advances_significantly(void)
{
    uint64_t t_before, t_after, delta;

    systick_test_setup();

    mword_t status = mk_cpulock_lock();
    mk_time_advance_to(mk_time_now_ns());

    t_before = mk_time_now_ns();
    SysTick_Handler();
    t_after = mk_time_now_ns();

    mk_time_reset_ns();
    mk_cpulock_set(status);

    delta = t_after - t_before;
    TEST_ASSERT(delta >= 100, "time should advance by at least 100ns");
    TEST_ASSERT(delta <= 100000000ULL, "time delta should be sane (< 100ms)");

    systick_test_teardown();
    return 0;
}

/**
 * @brief 验证 SysTick_Handler 推进 sys_tick_cnt (非递减)
 *
 * NO_HZ_IDLE 路径中 sys_tick_cnt += ns_to_ticks(elapsed_ns)。
 * 正常情况下 elapsed_ns ≈ 1ms → 1 tick，但 g_last_reload 可能
 * 被前序 systick_arm 设为较小值，因此仅验证非递减。
 */
static int test_systick_tick_non_decreasing(void)
{
    umword_t before, after;

    systick_test_setup();

    mword_t status = mk_cpulock_lock();
    mk_time_advance_to(mk_time_now_ns());

    before = mk_sys_tick_cnt_get();
    SysTick_Handler();
    after = mk_sys_tick_cnt_get();

    mk_time_reset_ns();
    mk_cpulock_set(status);

    TEST_ASSERT(after >= before, "sys_tick_cnt must be non-decreasing");

    systick_test_teardown();
    return 0;
}

/**
 * @brief 验证多次连续调用 SysTick_Handler 的 ISR 计数累积
 */
static int test_systick_multiple_calls_isr_count(void)
{
    umword_t before, after;

    systick_test_setup();

    mword_t status = mk_cpulock_lock();
    mk_time_advance_to(mk_time_now_ns());

    before = mk_systick_isr_count();
    SysTick_Handler();
    SysTick_Handler();
    SysTick_Handler();
    after = mk_systick_isr_count();

    mk_time_reset_ns();
    mk_cpulock_set(status);

    TEST_ASSERT(after == before + 3, "isr_count should increment by 3");

    systick_test_teardown();
    return 0;
}

/**
 * @brief 验证无定时器时 SysTick_Handler 后 SysTick 被禁用
 *
 * systick_program_next 在 next_event_ns 返回 0 时禁用 SysTick。
 */
static int test_systick_disarms_without_timers(void)
{
    bool_t armed;

    systick_test_setup();

    /* 确保无定时器 */
    mk_timer_subsys_reset();

    mword_t status = mk_cpulock_lock();
    mk_time_advance_to(mk_time_now_ns()); /* 禁用 SysTick */

    SysTick_Handler();

    armed = mk_systick_is_armed();

    mk_time_reset_ns();
    mk_cpulock_set(status);

    TEST_ASSERT(!armed, "SysTick should be disarmed when no timers pending");

    systick_test_teardown();
    return 0;
}

/**
 * @brief 验证有待处理定时器时 SysTick_Handler 后 SysTick 被武装
 *
 * SysTick_Handler 末尾调用 systick_program_next，发现有待处理定时器
 * 后通过 systick_arm 重新武装 SysTick。
 */
static int test_systick_arms_with_pending_timer(void)
{
    mk_timer_t tmr;
    bool_t armed;

    systick_test_setup();
    mk_timer_init(&tmr, systick_test_cb, NULL);

    mword_t status = mk_cpulock_lock();

    /* 启动一个远期定时器 (1秒) — 在 cpulock 下安全调用 */
    mk_timer_start(&tmr, 1000000000ULL);
    TEST_ASSERT(mk_timer_is_active(&tmr), "timer should be active");

    /* 禁用 SysTick 但保留定时器 */
    mk_time_advance_to(mk_time_now_ns());
    TEST_ASSERT(!mk_systick_is_armed(), "precondition: SysTick disarmed");

    SysTick_Handler();

    armed = mk_systick_is_armed();

    mk_time_reset_ns();
    mk_timer_stop(&tmr);
    mk_cpulock_set(status);

    TEST_ASSERT(armed, "SysTick should be armed with pending timer");

    systick_test_teardown();
    return 0;
}

/**
 * @brief 验证 SysTick_Handler 处理已到期的定时器
 *
 * 启动零超时定时器，SysTick_Handler 推进时间后定时器到期，
 * 回调应在 mk_timer_process_expired 中被触发。
 */
static int test_systick_fires_expired_timer(void)
{
    mk_timer_t tmr;
    int cb_count;

    systick_test_setup();
    mk_timer_init(&tmr, systick_test_cb, NULL);

    mword_t status = mk_cpulock_lock();

    /* 零超时 — 立即到期，但需 SysTick_Handler 推进时间后触发 */
    mk_timer_start(&tmr, 0ULL);
    TEST_ASSERT(g_systick_cb_count == 0, "callback should not fire before handler");

    SysTick_Handler();

    cb_count = g_systick_cb_count;

    mk_time_reset_ns();
    mk_timer_stop(&tmr);
    mk_cpulock_set(status);

    TEST_ASSERT(cb_count >= 1, "expired timer callback should fire");

    systick_test_teardown();
    return 0;
}

/**
 * @brief 验证 SysTick_Handler 不处理未到期的定时器
 *
 * 启动 10 秒定时器，SysTick_Handler 仅推进约 1ms，
 * 定时器不应被触发。
 */
static int test_systick_does_not_fire_future_timer(void)
{
    mk_timer_t tmr;
    int cb_count;

    systick_test_setup();
    mk_timer_init(&tmr, systick_test_cb, NULL);

    mword_t status = mk_cpulock_lock();

    /* 10 秒定时器 — 远未到期 */
    mk_timer_start(&tmr, 10000000000ULL);

    SysTick_Handler();

    cb_count = g_systick_cb_count;

    mk_time_reset_ns();
    mk_timer_stop(&tmr);
    mk_cpulock_set(status);

    TEST_ASSERT(cb_count == 0, "future timer should not fire");

    systick_test_teardown();
    return 0;
}

/**
 * @brief 验证无定时器、无就绪线程时 SysTick_Handler 不崩溃
 */
static int test_systick_no_crash_empty(void)
{
    systick_test_setup();

    mword_t status = mk_cpulock_lock();
    mk_time_advance_to(mk_time_now_ns());

    SysTick_Handler();
    SysTick_Handler();

    mk_time_reset_ns();
    mk_cpulock_set(status);

    /* 若执行到这里说明没有崩溃 */
    TEST_ASSERT(1, "no crash with empty subsystems");

    systick_test_teardown();
    return 0;
}

/**
 * @brief 验证多次调用 SysTick_Handler 时间保持单调
 */
static int test_systick_monotonicity_across_calls(void)
{
    uint64_t t0, t1, t2, t3;

    systick_test_setup();

    mword_t status = mk_cpulock_lock();
    mk_time_advance_to(mk_time_now_ns());

    t0 = mk_time_now_ns();
    SysTick_Handler();
    t1 = mk_time_now_ns();
    SysTick_Handler();
    t2 = mk_time_now_ns();
    SysTick_Handler();
    t3 = mk_time_now_ns();

    mk_time_reset_ns();
    mk_cpulock_set(status);

    TEST_ASSERT(t1 >= t0, "time monotonically non-decreasing (call 1)");
    TEST_ASSERT(t2 >= t1, "time monotonically non-decreasing (call 2)");
    TEST_ASSERT(t3 >= t2, "time monotonically non-decreasing (call 3)");

    systick_test_teardown();
    return 0;
}

/**
 * @brief 验证 SysTick_Handler 后定时器链表完整性
 *
 * 同时启动到期 (零超时) 和未到期 (1秒) 两个定时器，
 * SysTick_Handler 应仅触发到期的定时器，未到期的保持活跃。
 */
static int test_systick_timer_list_intact_after_handler(void)
{
    mk_timer_t tmr_a, tmr_b;
    int cb_count;
    bool_t a_active, b_active;

    systick_test_setup();
    mk_timer_init(&tmr_a, systick_test_cb, NULL);
    mk_timer_init(&tmr_b, systick_test_cb, NULL);

    mword_t status = mk_cpulock_lock();

    /* tmr_a: 零超时（到期），tmr_b: 1秒（未到期） */
    mk_timer_start(&tmr_a, 0ULL);
    mk_timer_start(&tmr_b, 1000000000ULL);

    SysTick_Handler();

    cb_count = g_systick_cb_count;
    a_active = mk_timer_is_active(&tmr_a);
    b_active = mk_timer_is_active(&tmr_b);

    mk_time_reset_ns();
    mk_timer_stop(&tmr_a);
    mk_timer_stop(&tmr_b);
    mk_cpulock_set(status);

    TEST_ASSERT(cb_count == 1, "only expired timer A should fire");
    TEST_ASSERT(!a_active, "A should be stopped after firing");
    TEST_ASSERT(b_active, "B should remain active (not expired)");

    systick_test_teardown();
    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t systick_tests[] = {
    {"systick_isr_count_increments", test_systick_isr_count_increments},
    {"systick_time_non_decreasing", test_systick_time_non_decreasing},
    {"systick_time_advances_significantly", test_systick_time_advances_significantly},
    {"systick_tick_non_decreasing", test_systick_tick_non_decreasing},
    {"systick_multiple_calls_isr_count", test_systick_multiple_calls_isr_count},
    {"systick_disarms_without_timers", test_systick_disarms_without_timers},
    {"systick_arms_with_pending_timer", test_systick_arms_with_pending_timer},
    {"systick_fires_expired_timer", test_systick_fires_expired_timer},
    {"systick_does_not_fire_future_timer", test_systick_does_not_fire_future_timer},
    {"systick_no_crash_empty", test_systick_no_crash_empty},
    {"systick_monotonicity_across_calls", test_systick_monotonicity_across_calls},
    {"systick_timer_list_intact", test_systick_timer_list_intact_after_handler},
};

test_suite_t systick_test_suite = {
    .name = "systick",
    .tests = systick_tests,
    .count = ARRARY_LEN(systick_tests),
};
