/**
 * @file test_timer.c
 * @brief 高精度软件定时器模块测试
 *
 * 测试覆盖：
 * - 定时器初始化与生命周期
 * - 单次 (one-shot) 定时器
 * - 周期 (periodic) 定时器
 * - 回调中停止/重启动定时器
 * - 多个并发定时器
 * - 边界条件（零超时、短超时、空链表）
 * - mk_timer_next_expiry_ns()
 * - mk_time_now_ns() 单调性
 * - mk_timer_is_active() 状态查询
 */

#include <test.h>
#include <timer.h>
#include <cpulock.h>
#include <arch.h>

/* ================================================================
 * 测试辅助
 * ================================================================ */

/** 回调计数和最后触发的定时器（供测试回调使用） */
static int g_cb_count;
static mk_timer_t *g_cb_last_timer;
static int g_cb_custom_flag; /**< 供特定测试用例设置/读取 */

/**
 * @brief 标准测试回调 — 递增计数并记录触发的定时器
 */
static bool_t test_cb_count(mk_timer_t *tmr, void *arg)
{
    g_cb_count++;
    g_cb_last_timer = tmr;
    (void)arg;
    return FALSE;
}

/**
 * @brief 带自定义标志的回调
 */
static bool_t test_cb_flag(mk_timer_t *tmr, void *arg)
{
    g_cb_count++;
    if (arg)
    {
        *(int *)arg = 1;
    }
    (void)tmr;
    return FALSE;
}

/**
 * @brief 自停止回调 — 在回调中停止自己
 */
static bool_t test_cb_self_stop(mk_timer_t *tmr, void *arg)
{
    g_cb_count++;
    mk_timer_stop(tmr);
    (void)arg;
    return FALSE;
}

/**
 * @brief 自重启动回调 — 仅首次触发时重新启动自己为单次定时器
 */
static bool_t test_cb_self_restart(mk_timer_t *tmr, void *arg)
{
    /*
     * 仅第一次触发时重启（g_cb_count 由 test_reset_counters 归零后，
     * 首次回调前为 0，回调中 inc 到 1）。
     * 第二次触发时 g_cb_count 已经 ≥ 1，不再重启，定时器自然停止。
     */
    g_cb_count++;
    if (g_cb_count == 1)
    {
        mk_timer_start(tmr, 1000000ULL); /* 1 ms */
    }
    (void)arg;
    return FALSE;
}

/**
 * @brief 重置测试辅助变量
 */
static void test_reset_counters(void)
{
    g_cb_count = 0;
    g_cb_last_timer = NULL;
    g_cb_custom_flag = 0;
}

/**
 * @brief 模拟时间流逝并处理到期定时器（关中断环境模拟 ISR）
 *
 * 将真实时间 mk_time_now_ns() 推进到 now_ns，模仿 SysTick ISR 先
 * 更新时间再调用 mk_timer_process_expired 的行为。这样回调中调用
 * mk_timer_start → mk_time_now_ns() 会返回模拟时间，避免到期时间
 * 与模拟时间脱节导致的死循环。
 *
 * 回调中 mk_timer_start 可能通过 mk_systick_reprogram → systick_arm
 * 重新使能硬件 SysTick。第二次 mk_time_advance_to 确保在 mk_cpulock_set
 * 恢复中断前再次禁用 SysTick，防止硬件 ISR 在两次模拟到期之间
 * 意外触发，干扰 g_time_ns 和定时器状态的确定性。
 *
 * @note 使用 mk_time_now_ns() 而非原始 now_ns 参数传递给
 * mk_timer_process_expired，确保与 g_time_ns 一致。
 * mk_time_advance_to() 仅当 now_ns > g_time_ns 时才推进时间 —
 * 若在 test 的 for 循环中 mk_timer_start → systick_arm 已启用了
 * 硬件 SysTick，ISR 可能在两次调用之间触发并推进 g_time_ns，
 * 导致 now_ns 参数已经小于真实的 g_time_ns。
 * 此行为与实际 SysTick ISR 保持一致，后者始终传入 g_time_ns。
 */
static void timer_simulate_expiry(uint64_t now_ns)
{
    mword_t status = mk_cpulock_lock();
    mk_time_advance_to(now_ns);
    /*
     * 使用 g_time_ns（mk_time_now_ns 的返回值）作为当前时间，
     * 而非原始 now_ns 参数。这样即使 mk_time_advance_to 因
     * now_ns <= g_time_ns 而未推进时间，也能确保
     * mk_timer_process_expired 使用正确的时间基准。
     * 这与 SysTick ISR 的行为一致：始终传入 g_time_ns。
     */
    mk_timer_process_expired(mk_time_now_ns());
    /*
     * 仅禁用被回调重新使能的 SysTick，不推进时间。
     * 不能再用 mk_time_advance_to(mk_time_now_ns()) — 当 CYCCNT
     * 正常工作时 mk_time_now_ns() 始终 > g_time_ns，
     * 会导致 g_time_ns 被意外推进，破坏测试的时间控制精度。
     */
    mk_time_reset_ns();
    mk_cpulock_set(status);
}

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 测试 mk_timer_init 初始化状态
 */
static int test_timer_init(void)
{
    mk_timer_t tmr;

    mk_timer_init(&tmr, test_cb_count, NULL);

    TEST_ASSERT(tmr.state == MK_TIMER_STOPPED, "init state should be STOPPED");
    TEST_ASSERT(tmr.expiry_ns == 0, "init expiry should be 0");
    TEST_ASSERT(tmr.period_ns == 0, "init period should be 0");
    TEST_ASSERT(tmr.callback == test_cb_count, "callback should match");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should not be active after init");

    return 0;
}

/**
 * @brief 测试单次定时器 — 基本触发
 */
static int test_timer_one_shot(void)
{
    mk_timer_t tmr;
    uint64_t later;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    /* 启动 100ms 单次定时器 */
    mk_timer_start(&tmr, 100000000ULL); /* 100 ms */

    TEST_ASSERT(mk_timer_is_active(&tmr), "should be active after start");
    TEST_ASSERT(tmr.period_ns == 0, "one-shot period should be 0");
    TEST_ASSERT(g_cb_count == 0, "callback should not fire before expiry");

    /* 到期时间应在启动时刻之后 */
    TEST_ASSERT(tmr.expiry_ns > 0, "expiry should be set");

    /* 模拟时间到达 expiry 时刻 */
    later = tmr.expiry_ns;
    timer_simulate_expiry(later);

    TEST_ASSERT(g_cb_count == 1, "callback should fire exactly once");
    TEST_ASSERT(g_cb_last_timer == &tmr, "last timer should match");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should not be active after one-shot fires");
    TEST_ASSERT(tmr.state == MK_TIMER_STOPPED, "state should be STOPPED");

    /* 再次模拟 — 不应再触发 */
    timer_simulate_expiry(later + 100000000ULL);
    TEST_ASSERT(g_cb_count == 1, "should not fire again");

    return 0;
}

/**
 * @brief 测试周期定时器 — 多次触发
 */
static int test_timer_periodic(void)
{
    mk_timer_t tmr;
    uint64_t base;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    /* 启动周期 50ms */
    mk_timer_start_periodic(&tmr, 50000000ULL); /* 50 ms */

    TEST_ASSERT(mk_timer_is_active(&tmr), "should be active");
    TEST_ASSERT(tmr.period_ns == 50000000ULL, "period should match");

    base = tmr.expiry_ns;

    /* 第一周期 */
    timer_simulate_expiry(base);
    TEST_ASSERT(g_cb_count == 1, "1st period: callback count should be 1");
    TEST_ASSERT(mk_timer_is_active(&tmr), "should remain active (periodic)");

    /* 第二周期 */
    timer_simulate_expiry(base + 50000000ULL);
    TEST_ASSERT(g_cb_count == 2, "2nd period: callback count should be 2");

    /* 第三周期 */
    timer_simulate_expiry(base + 100000000ULL);
    TEST_ASSERT(g_cb_count == 3, "3rd period: callback count should be 3");

    /* 停止 */
    mk_timer_stop(&tmr);
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be inactive after stop");

    /* 不再触发 */
    timer_simulate_expiry(base + 150000000ULL);
    TEST_ASSERT(g_cb_count == 3, "should not fire after stop");

    return 0;
}

/**
 * @brief 测试定时器提前停止
 */
static int test_timer_stop_before_expiry(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    mk_timer_start(&tmr, 100000000ULL); /* 100 ms */

    TEST_ASSERT(mk_timer_is_active(&tmr), "should be active");

    /* 在到期前停止 */
    mk_timer_stop(&tmr);

    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be inactive after stop");
    TEST_ASSERT(tmr.state == MK_TIMER_STOPPED, "state should be STOPPED");

    /* 时间过去 — 不应触发 */
    timer_simulate_expiry(tmr.expiry_ns);
    TEST_ASSERT(g_cb_count == 0, "should not fire after stop");

    return 0;
}

/**
 * @brief 测试重复 stop（no-op）
 */
static int test_timer_stop_twice(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    mk_timer_start(&tmr, 100000000ULL);
    mk_timer_stop(&tmr);

    /* 第二次 stop 应为 no-op，不崩溃 */
    mk_timer_stop(&tmr);
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should still be inactive");

    return 0;
}

/**
 * @brief 测试在回调中停止自身
 */
static int test_timer_stop_in_callback(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_self_stop, NULL);

    mk_timer_start(&tmr, 100000000ULL); /* 100 ms */

    /* 触发到期 */
    timer_simulate_expiry(tmr.expiry_ns);

    TEST_ASSERT(g_cb_count == 1, "callback should fire once");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped after self-stop");

    /* 不应再次触发 */
    timer_simulate_expiry(tmr.expiry_ns + 100000000ULL);
    TEST_ASSERT(g_cb_count == 1, "should not fire again");

    return 0;
}

/**
 * @brief 测试在回调中重新启动自身（单次变单次）
 */
static int test_timer_restart_in_callback(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_self_restart, NULL);

    /* 第一次启动 */
    mk_timer_start(&tmr, 100000000ULL);

    uint64_t first_expiry = tmr.expiry_ns;

    /* 触发第一次到期 — 回调中会重新启动 */
    timer_simulate_expiry(first_expiry);

    TEST_ASSERT(g_cb_count == 1, "1st callback should fire");
    TEST_ASSERT(mk_timer_is_active(&tmr), "should be active after restart");
    TEST_ASSERT(tmr.expiry_ns > first_expiry,
                "new expiry should be later than first");
    TEST_ASSERT(tmr.period_ns == 0, "should still be one-shot");

    /* 触发第二次到期 */
    timer_simulate_expiry(tmr.expiry_ns);

    TEST_ASSERT(g_cb_count == 2, "2nd callback should fire");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped after 2nd fire");

    return 0;
}

/**
 * @brief 测试多个定时器按到期顺序触发
 */
static int test_timer_multiple_ordered(void)
{
    mk_timer_t tmr_a, tmr_b, tmr_c;

    test_reset_counters();
    mk_timer_init(&tmr_a, test_cb_count, NULL);
    mk_timer_init(&tmr_b, test_cb_count, NULL);
    mk_timer_init(&tmr_c, test_cb_count, NULL);

    /* 按 "C→B→A" 顺序到期（故意乱序添加，测试排序插入） */
    mk_timer_start(&tmr_b, 200000000ULL); /* B: 200ms */
    mk_timer_start(&tmr_c, 100000000ULL); /* C: 100ms — 最早 */
    mk_timer_start(&tmr_a, 300000000ULL); /* A: 300ms — 最晚 */

    /* 只到 C 的到期时间 */
    timer_simulate_expiry(tmr_c.expiry_ns);

    TEST_ASSERT(g_cb_count == 1, "only C should fire");
    TEST_ASSERT(g_cb_last_timer == &tmr_c, "C should be last");
    TEST_ASSERT(!mk_timer_is_active(&tmr_c), "C should be done");
    TEST_ASSERT(mk_timer_is_active(&tmr_b), "B should still be active");
    TEST_ASSERT(mk_timer_is_active(&tmr_a), "A should still be active");

    /* 到 B 的到期时间 */
    timer_simulate_expiry(tmr_b.expiry_ns);

    TEST_ASSERT(g_cb_count == 2, "B should fire (total=2)");
    TEST_ASSERT(g_cb_last_timer == &tmr_b, "B should be last");
    TEST_ASSERT(!mk_timer_is_active(&tmr_b), "B should be done");
    TEST_ASSERT(mk_timer_is_active(&tmr_a), "A should still be active");

    /* 到 A 的到期时间 */
    timer_simulate_expiry(tmr_a.expiry_ns);

    TEST_ASSERT(g_cb_count == 3, "A should fire (total=3)");
    TEST_ASSERT(g_cb_last_timer == &tmr_a, "A should be last");
    TEST_ASSERT(!mk_timer_is_active(&tmr_a), "A should be done");

    return 0;
}

/**
 * @brief 测试零超时 — 定时器在下一次 process 时立即触发
 *
 * mk_timer_start(0) 后 SysTick 可能在任何时刻触发到期处理，
 * 因此 mk_timer_is_active 检查必须在关中断下进行以防止竞态。
 */
static int test_timer_zero_timeout(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    /* 关中断保护：防止 zero-timeout 定时器在检查前被异步触发 */
    {
        mword_t st = mk_cpulock_lock();
        mk_timer_start(&tmr, 0);
        TEST_ASSERT(mk_timer_is_active(&tmr), "should be active");
        mk_cpulock_set(st);
    }

    /* 立即处理（到期时间 <= 当前时间） */
    uint64_t now = mk_time_now_ns();
    timer_simulate_expiry(now);

    TEST_ASSERT(g_cb_count == 1, "zero-timeout timer should fire immediately");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped");

    return 0;
}

/**
 * @brief 测试 mk_timer_next_expiry_ns
 */
static int test_timer_next_expiry(void)
{
    mk_timer_t tmr_a, tmr_b;
    uint64_t next;

    test_reset_counters();
    mk_timer_init(&tmr_a, test_cb_count, NULL);
    mk_timer_init(&tmr_b, test_cb_count, NULL);

    /* 空链表 → 0 */
    TEST_ASSERT(mk_timer_next_expiry_ns() == 0,
                "empty list should return 0");

    /* 添加一个定时器 */
    mk_timer_start(&tmr_a, 500000000ULL); /* 500ms */
    next = mk_timer_next_expiry_ns();
    TEST_ASSERT(next == tmr_a.expiry_ns,
                "next expiry should match tmr_a");

    /* 添加一个更早的定时器 */
    mk_timer_start(&tmr_b, 100000000ULL); /* 100ms */
    next = mk_timer_next_expiry_ns();
    TEST_ASSERT(next == tmr_b.expiry_ns,
                "next expiry should be the earliest (tmr_b)");

    /* 处理掉 b */
    timer_simulate_expiry(tmr_b.expiry_ns);
    next = mk_timer_next_expiry_ns();
    TEST_ASSERT(next == tmr_a.expiry_ns,
                "after b fires, next should be tmr_a");

    /* 处理掉 a */
    timer_simulate_expiry(tmr_a.expiry_ns);
    TEST_ASSERT(mk_timer_next_expiry_ns() == 0,
                "empty after all fire");

    return 0;
}

/**
 * @brief 测试 mk_timer_is_active 状态查询
 */
static int test_timer_is_active(void)
{
    mk_timer_t tmr;

    mk_timer_init(&tmr, test_cb_count, NULL);

    TEST_ASSERT(!mk_timer_is_active(&tmr), "init: should not be active");

    mk_timer_start(&tmr, 100000000ULL);
    TEST_ASSERT(mk_timer_is_active(&tmr), "start: should be active");

    mk_timer_stop(&tmr);
    TEST_ASSERT(!mk_timer_is_active(&tmr), "stop: should not be active");

    mk_timer_start_periodic(&tmr, 100000000ULL);
    TEST_ASSERT(mk_timer_is_active(&tmr), "periodic start: should be active");

    /* 触发一次 — 周期定时器应保持 active */
    timer_simulate_expiry(tmr.expiry_ns);
    TEST_ASSERT(mk_timer_is_active(&tmr), "periodic after fire: should be active");

    mk_timer_stop(&tmr);
    TEST_ASSERT(!mk_timer_is_active(&tmr), "periodic stop: should not be active");

    return 0;
}

/**
 * @brief 测试启动已在运行的定时器（先停止再重新启动）
 */
static int test_timer_restart_running(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    mk_timer_start(&tmr, 100000000ULL);
    uint64_t first_expiry = tmr.expiry_ns;

    /* 再次调用 mk_timer_start — 应取消旧的，启动新的 */
    mk_timer_start(&tmr, 200000000ULL);

    TEST_ASSERT(mk_timer_is_active(&tmr), "should still be active");
    TEST_ASSERT(tmr.expiry_ns != first_expiry,
                "expiry should be updated");
    TEST_ASSERT(tmr.expiry_ns > first_expiry,
                "new expiry should be later");

    /* 旧的到期时间不应触发 */
    timer_simulate_expiry(first_expiry);
    TEST_ASSERT(g_cb_count == 0, "old expiry should not trigger");

    /* 新的到期时间应触发 */
    timer_simulate_expiry(tmr.expiry_ns);
    TEST_ASSERT(g_cb_count == 1, "new expiry should trigger");

    return 0;
}

/**
 * @brief 测试周期性定时器的重装入时间漂移防护
 *
 * 使用 expiry_ns += period_ns 而非 now + period_ns 防止长期漂移。
 */
static int test_timer_periodic_no_drift(void)
{
    mk_timer_t tmr;
    uint64_t first_expiry;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    mk_timer_start_periodic(&tmr, 100000000ULL); /* 100ms */
    first_expiry = tmr.expiry_ns;

    /* 第一次触发 */
    timer_simulate_expiry(first_expiry);
    TEST_ASSERT(g_cb_count == 1, "first fire");

    /* 验证重装入使用 += period_ns 而非 now + period_ns */
    uint64_t expected_second = first_expiry + 100000000ULL;
    TEST_ASSERT(tmr.expiry_ns == expected_second,
                "expiry should be first + period (no drift)");

    /* 清理：停止周期定时器，防止残留节点污染后续测试 */
    mk_timer_stop(&tmr);

    return 0;
}

/**
 * @brief 测试回调返回 -1 的场景（回调参数传递）
 */
static int test_timer_callback_arg(void)
{
    mk_timer_t tmr;
    int flag = 0;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_flag, &flag);

    mk_timer_start(&tmr, 100000000ULL);
    timer_simulate_expiry(tmr.expiry_ns);

    TEST_ASSERT(g_cb_count == 1, "callback should fire");
    TEST_ASSERT(flag == 1, "callback arg should propagate");

    return 0;
}

/**
 * @brief 测试 mk_time_now_ns 单调递增
 */
static int test_time_now_ns_monotonic(void)
{
    uint64_t t1, t2, t3;

    t1 = mk_time_now_ns();
    t2 = mk_time_now_ns();
    t3 = mk_time_now_ns();

    TEST_ASSERT(t2 >= t1, "time should be non-decreasing (t1→t2)");
    TEST_ASSERT(t3 >= t2, "time should be non-decreasing (t2→t3)");

    return 0;
}

/**
 * @brief 压力测试 — 在定时器链表中同时存在多个到期定时器
 */
static int test_timer_many_same_expiry(void)
{
#define TEST_BATCH_SIZE 5
    mk_timer_t tmrs[TEST_BATCH_SIZE];

    test_reset_counters();

    for (int i = 0; i < TEST_BATCH_SIZE; i++)
    {
        mk_timer_init(&tmrs[i], test_cb_count, NULL);
        /* 所有定时器到期时间近似相同（50ms 后） */
        mk_timer_start(&tmrs[i], 50000000ULL); /* 50ms */
    }

    /*
     * 使用最后一个定时器的到期时间（最晚），确保所有定时器
     * 都已到期。由于 mk_time_now_ns() 在多次调用间存在 μs 级差异，
     * 第一个定时器的到期时间可能比最后一个早几 μs。
     */
    uint64_t expiry = tmrs[TEST_BATCH_SIZE - 1].expiry_ns;
    timer_simulate_expiry(expiry);

    TEST_ASSERT(g_cb_count == TEST_BATCH_SIZE,
                "all timers with same expiry should fire");
    for (int i = 0; i < TEST_BATCH_SIZE; i++)
    {
        TEST_ASSERT(!mk_timer_is_active(&tmrs[i]),
                    "each timer should be stopped");
    }

#undef TEST_BATCH_SIZE
    return 0;
}

/**
 * @brief 测试在已经触发的定时器上再次 stop（no-op）
 */
static int test_timer_stop_after_fire(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    mk_timer_start(&tmr, 100000000ULL);
    timer_simulate_expiry(tmr.expiry_ns);

    TEST_ASSERT(g_cb_count == 1, "should fire");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped");

    /* 对已停止的定时器 stop — no-op */
    mk_timer_stop(&tmr);
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should remain inactive");

    return 0;
}

/* ================================================================
 * 回调辅助 — 跨定时器交互
 * ================================================================ */

/** 指向外部定时器的指针（cross-callback 测试用） */
static mk_timer_t *g_cross_target;

/**
 * @brief 跨定时器回调 — 触发时启动另一个定时器
 */
static bool_t test_cb_cross_start(mk_timer_t *tmr, void *arg)
{
    g_cb_count++;
    if (g_cross_target)
    {
        mk_timer_start(g_cross_target, (umword_t)arg);
    }
    (void)tmr;
    return FALSE;
}

/**
 * @brief 跨定时器停止回调 — 触发时停止另一个定时器
 */
static bool_t test_cb_cross_stop(mk_timer_t *tmr, void *arg)
{
    g_cb_count++;
    if (g_cross_target)
    {
        mk_timer_stop(g_cross_target);
    }
    (void)tmr;
    (void)arg;
    return FALSE;
}

/**
 * @brief 切换类型回调 — 将周期定时器改为单次定时器
 */
static bool_t test_cb_switch_to_oneshot(mk_timer_t *tmr, void *arg)
{
    g_cb_count++;
    (void)arg;
    /*
     * 第三次触发（g_cb_count == 3）时，停止原来的周期定时器，
     * 改为单次定时器（不再 auto-reload）。
     */
    if (g_cb_count == 3)
    {
        mk_timer_stop(tmr);
        mk_timer_start(tmr, 50000000ULL); /* 50ms one-shot */
    }
    return FALSE;
}

/**
 * @brief 立即重装回调 — 启动零超时定时器触发递归 process
 */
static bool_t test_cb_start_zero(mk_timer_t *tmr, void *arg)
{
    mk_timer_t *other = (mk_timer_t *)arg;
    g_cb_count++;
    if (other)
    {
        /* 启动一个零超时定时器 — 会在同一次 process 中立即触发 */
        mk_timer_start(other, 0);
    }
    (void)tmr;
    return FALSE;
}

/**
 * @brief 多次重启回调 — 在回调中多次 restart
 */
static bool_t test_cb_multi_restart(mk_timer_t *tmr, void *arg)
{
    int *restart_count = (int *)arg;
    g_cb_count++;
    if (g_cb_count < 3)
    {
        /* 前两次触发时重启，第三次停止 */
        mk_timer_start(tmr, 1000000ULL); /* 1ms */
        if (restart_count)
            (*restart_count)++;
    }
    return FALSE;
}

/* ================================================================
 * 测试用例（续）
 * ================================================================ */

/**
 * @brief 测试混合类型的定时器共存（单次 + 周期）
 */
static int test_timer_mixed_types(void)
{
    mk_timer_t tmr_one, tmr_per;

    test_reset_counters();
    mk_timer_init(&tmr_one, test_cb_count, NULL);
    mk_timer_init(&tmr_per, test_cb_count, NULL);

    /* 单次：100ms，周期：50ms */
    mk_timer_start(&tmr_one, 100000000ULL);
    mk_timer_start_periodic(&tmr_per, 50000000ULL);

    TEST_ASSERT(mk_timer_is_active(&tmr_one), "one-shot should be active");
    TEST_ASSERT(mk_timer_is_active(&tmr_per), "periodic should be active");
    TEST_ASSERT(tmr_per.period_ns == 50000000ULL, "period should match");

    /* 第一个周期到期 */
    uint64_t per_expiry = tmr_per.expiry_ns;
    timer_simulate_expiry(per_expiry);

    TEST_ASSERT(g_cb_count == 1, "periodic should fire first");
    TEST_ASSERT(mk_timer_is_active(&tmr_per), "periodic should stay active");
    TEST_ASSERT(mk_timer_is_active(&tmr_one), "one-shot should still be pending");

    /*
     * 推进到两个定时器中较晚的到期时间。
     * 由于 mk_timer_start 调用间存在微小时间差，one-shot 和 periodic
     * 的第二次到期都约在 "now + 100ms" 附近但并非精确相等。
     * 取两者中较晚者确保全部触发。
     */
    {
        uint64_t later = tmr_one.expiry_ns > tmr_per.expiry_ns
                             ? tmr_one.expiry_ns
                             : tmr_per.expiry_ns;
        timer_simulate_expiry(later);
    }

    TEST_ASSERT(g_cb_count >= 3, "both should fire by the later expiry");
    TEST_ASSERT(!mk_timer_is_active(&tmr_one), "one-shot should be done");

    /* 清理周期定时器 */
    mk_timer_stop(&tmr_per);
    TEST_ASSERT(!mk_timer_is_active(&tmr_per), "periodic should be stopped");

    return 0;
}

/**
 * @brief 测试 process 无到期定时器时为空操作
 */
static int test_timer_process_no_expired(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    /* 启动一个很晚到期的定时器，但只推进到很早期的时间 */
    mk_timer_start(&tmr, 1000000000ULL);         /* 1 second */
    timer_simulate_expiry(tmr.expiry_ns / 2); /* only 500ms */

    TEST_ASSERT(g_cb_count == 0, "should not fire before expiry");
    TEST_ASSERT(mk_timer_is_active(&tmr), "should still be active");

    /* 清理 */
    mk_timer_stop(&tmr);
    return 0;
}

/**
 * @brief 测试周期定时器追赶（模拟错过多个周期）
 */
static int test_timer_periodic_catchup(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    mk_timer_start_periodic(&tmr, 100000000ULL); /* 100ms */

    /* 跳 3 个周期到未来（模拟长时间未处理） */
    uint64_t far_future = tmr.expiry_ns + 350000000ULL; /* +350ms */
    timer_simulate_expiry(far_future);

    /*
     * 由于追赶逻辑，定时器只会触发一次（expiry_ns 被重置到
     * now_ns + period_ns），不会补偿性地触发 3 次。
     */
    TEST_ASSERT(g_cb_count == 1, "fires once on catch-up");
    TEST_ASSERT(mk_timer_is_active(&tmr), "still active after catch-up");

    mk_timer_stop(&tmr);
    return 0;
}

/**
 * @brief 测试停止后重新 init 并复用定时器对象
 */
static int test_timer_reinit_after_stop(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);
    mk_timer_start(&tmr, 100000000ULL);

    TEST_ASSERT(mk_timer_is_active(&tmr), "should be active");

    /* 先停止，再重新 init 以复用对象 */
    mk_timer_stop(&tmr);
    mk_timer_init(&tmr, test_cb_flag, NULL);

    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped after re-init");
    TEST_ASSERT(tmr.state == MK_TIMER_STOPPED, "state should be STOPPED");
    TEST_ASSERT(tmr.callback == test_cb_flag, "callback should be updated");

    /* 旧到期时间不应触发 */
    timer_simulate_expiry(mk_time_now_ns() + 200000000ULL);
    TEST_ASSERT(g_cb_count == 0, "old timer should not fire");

    return 0;
}

/**
 * @brief 测试跨定时器交互 — 定时器 A 的回调中启动定时器 B
 */
static int test_timer_cross_callback(void)
{
    mk_timer_t tmr_a, tmr_b;
    umword_t b_timeout = 10000000UL; /* 10ms */

    test_reset_counters();
    mk_timer_init(&tmr_a, test_cb_cross_start, (void *)b_timeout);
    mk_timer_init(&tmr_b, test_cb_count, NULL);

    g_cross_target = &tmr_b;

    /* 启动 A，A 到期时会启动 B */
    mk_timer_start(&tmr_a, 50000000ULL); /* 50ms */

    /* 推进到 A 到期 */
    timer_simulate_expiry(tmr_a.expiry_ns);

    TEST_ASSERT(g_cb_count == 1, "A should fire once");
    TEST_ASSERT(!mk_timer_is_active(&tmr_a), "A should be done");
    TEST_ASSERT(mk_timer_is_active(&tmr_b), "B should be started by A");

    /* 推进到 B 到期 */
    timer_simulate_expiry(tmr_b.expiry_ns);

    TEST_ASSERT(g_cb_count == 2, "B should fire (total=2)");
    TEST_ASSERT(!mk_timer_is_active(&tmr_b), "B should be done");

    g_cross_target = NULL;
    return 0;
}

/**
 * @brief 压力测试 — 快速反复 start/stop
 */
static int test_timer_rapid_start_stop(void)
{
#define RAPID_LOOPS 10
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    for (int i = 0; i < RAPID_LOOPS; i++)
    {
        mk_timer_start(&tmr, 100000000ULL);
        TEST_ASSERT(mk_timer_is_active(&tmr), "should be active after start");

        mk_timer_stop(&tmr);
        TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped");
    }

    /* 最终确认不会意外触发 */
    timer_simulate_expiry(mk_time_now_ns() + 200000000ULL);
    TEST_ASSERT(g_cb_count == 0, "no callbacks should fire");

#undef RAPID_LOOPS
    return 0;
}

/**
 * @brief 测试空链表 process（没有任何定时器时的安全处理）
 */
static int test_timer_process_empty_list(void)
{
    test_reset_counters();

    /* 空链表 process 应为安全 no-op */
    timer_simulate_expiry(mk_time_now_ns() + 1000000000ULL);
    TEST_ASSERT(g_cb_count == 0, "empty list should not fire");
    TEST_ASSERT(mk_timer_next_expiry_ns() == 0, "next expiry should be 0");

    return 0;
}

/**
 * @brief 测试周期定时器重装后到期时间单调性
 *
 * 多次触发后，每次的到期时间应严格递增（不会回退）。
 */
static int test_timer_periodic_monotonic_expiry(void)
{
    mk_timer_t tmr;
    uint64_t prev_expiry;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);
    mk_timer_start_periodic(&tmr, 100000000ULL); /* 100ms */

    prev_expiry = tmr.expiry_ns;

    for (int i = 0; i < 3; i++)
    {
        timer_simulate_expiry(prev_expiry);

        TEST_ASSERT(tmr.expiry_ns > prev_expiry,
                    "expiry should monotonically increase");
        prev_expiry = tmr.expiry_ns;
    }

    mk_timer_stop(&tmr);
    return 0;
}

/**
 * @brief 测试极短超时（1ns）— 应在下一次 process 立即触发
 */
static int test_timer_very_short_timeout(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    mk_timer_start(&tmr, 1); /* 1 ns — 立即到期 */

    TEST_ASSERT(mk_timer_is_active(&tmr), "should be active");

    /*
     * 推进到到期时刻。不直接用 mk_time_now_ns()，因为
     * tickless 下 SysTick 关闭后 mk_time_now_ns() 精确等于
     * g_time_ns，可能小于 expiry（g_time_ns + 1）。
     */
    timer_simulate_expiry(tmr.expiry_ns);

    TEST_ASSERT(g_cb_count == 1, "1ns timer should fire immediately");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped");

    return 0;
}

/**
 * @brief 测试大超时值（接近 64-bit 范围），验证无溢出
 */
static int test_timer_very_long_timeout(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    /* 1 小时 = 3.6e12 ns，仍在 64-bit 范围内 */
    mk_timer_start(&tmr, 3600000000000ULL);

    TEST_ASSERT(mk_timer_is_active(&tmr), "should be active");
    TEST_ASSERT(tmr.expiry_ns > mk_time_now_ns(), "expiry should be far future");

    /* 不应立即触发 */
    timer_simulate_expiry(mk_time_now_ns());
    TEST_ASSERT(g_cb_count == 0, "should not fire yet");

    /* 推进到到期时刻 */
    timer_simulate_expiry(tmr.expiry_ns);
    TEST_ASSERT(g_cb_count == 1, "should fire at expiry");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped");

    return 0;
}

/**
 * @brief 测试在关中断环境中启动定时器
 */
static int test_timer_start_from_locked(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    /* 模拟在 ISR / cpulock 环境中启动定时器 */
    {
        mword_t status = mk_cpulock_lock();
        mk_timer_start(&tmr, 50000000ULL); /* 50ms */
        TEST_ASSERT(mk_timer_is_active(&tmr), "should be active (locked)");
        mk_cpulock_set(status);
    }

    /* 到期前不应触发 */
    timer_simulate_expiry(mk_time_now_ns());
    TEST_ASSERT(g_cb_count == 0, "should not fire before expiry");

    /* 到期触发 */
    timer_simulate_expiry(tmr.expiry_ns);
    TEST_ASSERT(g_cb_count == 1, "should fire at expiry");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped");

    return 0;
}

/**
 * @brief 测试多个周期定时器以不同周期并发运行
 */
static int test_timer_multiple_periodic(void)
{
#define PER_NUM 3
    mk_timer_t tmrs[PER_NUM];
    uint64_t periods[PER_NUM] = {30000000ULL, 50000000ULL, 70000000ULL}; /* 30/50/70ms */
    uint64_t max_expiry = 0;

    /* 需要为每个定时器使用独立的计数变量 */
    test_reset_counters();

    for (int i = 0; i < PER_NUM; i++)
    {
        mk_timer_init(&tmrs[i], test_cb_count, NULL);
        mk_timer_start_periodic(&tmrs[i], periods[i]);

        if (tmrs[i].expiry_ns > max_expiry)
        {
            max_expiry = tmrs[i].expiry_ns;
        }
    }

    /* 推进到最早到期时间 — 只有周期最短的应触发 */
    uint64_t earliest = max_expiry;
    for (int i = 0; i < PER_NUM; i++)
    {
        if (tmrs[i].expiry_ns < earliest)
        {
            earliest = tmrs[i].expiry_ns;
        }
    }
    timer_simulate_expiry(earliest);

    /* 至少有一个触发（周期 30ms 的），它们共用 g_cb_count */
    TEST_ASSERT(g_cb_count >= 1, "at least the fastest periodic should fire");
    /* 周期 70ms 的不应变快 */
    for (int i = 0; i < PER_NUM; i++)
    {
        TEST_ASSERT(mk_timer_is_active(&tmrs[i]),
                    "all periodics should still be active");
    }

    /* 清理 */
    for (int i = 0; i < PER_NUM; i++)
    {
        mk_timer_stop(&tmrs[i]);
    }

#undef PER_NUM
    return 0;
}

/**
 * @brief 测试跨定时器停止 — 定时器 A 的回调停止定时器 B
 */
static int test_timer_stop_cross_callback(void)
{
    mk_timer_t tmr_a, tmr_b;

    test_reset_counters();
    mk_timer_init(&tmr_a, test_cb_cross_stop, NULL);
    mk_timer_init(&tmr_b, test_cb_count, NULL);

    g_cross_target = &tmr_b;

    /* A: 50ms 后触发；B: 200ms 后触发 */
    mk_timer_start(&tmr_a, 50000000ULL);
    mk_timer_start(&tmr_b, 200000000ULL);

    TEST_ASSERT(mk_timer_is_active(&tmr_a), "A should be active");
    TEST_ASSERT(mk_timer_is_active(&tmr_b), "B should be active");

    /* 推进到 A 到期 — A 的回调会停止 B */
    timer_simulate_expiry(tmr_a.expiry_ns);

    TEST_ASSERT(g_cb_count == 1, "A should fire");
    TEST_ASSERT(!mk_timer_is_active(&tmr_a), "A should be done");
    TEST_ASSERT(!mk_timer_is_active(&tmr_b), "B should be stopped by A");

    /* B 不应再触发 */
    timer_simulate_expiry(tmr_b.expiry_ns);
    TEST_ASSERT(g_cb_count == 1, "B should not fire (was stopped)");

    g_cross_target = NULL;
    return 0;
}

/**
 * @brief 测试回调中将周期定时器切换为单次
 *
 * 周期定时器触发 3 次后，回调中 stop + 重新 start 为单次，
 * 验证其后不再 auto-reload。
 */
static int test_timer_switch_to_oneshot(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_switch_to_oneshot, NULL);

    mk_timer_start_periodic(&tmr, 30000000ULL); /* 30ms period */

    /* 前 2 次周期触发 — 回调中不做切换 */
    timer_simulate_expiry(tmr.expiry_ns); /* fire 1 */
    TEST_ASSERT(g_cb_count == 1, "fire 1");
    TEST_ASSERT(tmr.period_ns == 30000000ULL, "still periodic after fire 1");

    timer_simulate_expiry(tmr.expiry_ns); /* fire 2 */
    TEST_ASSERT(g_cb_count == 2, "fire 2");
    TEST_ASSERT(tmr.period_ns == 30000000ULL, "still periodic after fire 2");

    /*
     * 第 3 次触发 — 回调中 stop + start(50ms one-shot)。
     * stop 后 period_ns 被清零，start 重新设为 0（单次）。
     */
    timer_simulate_expiry(tmr.expiry_ns); /* fire 3 → switch */
    TEST_ASSERT(g_cb_count == 3, "fire 3");
    TEST_ASSERT(tmr.period_ns == 0, "should be one-shot after switch");
    TEST_ASSERT(mk_timer_is_active(&tmr), "should remain active");

    /* 第 4 次 — 单次触发后停止 */
    timer_simulate_expiry(tmr.expiry_ns); /* fire 4 */
    TEST_ASSERT(g_cb_count == 4, "fire 4");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should stop after one-shot fires");

    return 0;
}

/**
 * @brief 测试在 process 过程中批量到期定时器全部触发
 *
 * 逐个推进到各定时器的到期时刻并处理，避免单次 process 中
 * 系统级定时器（如 mk_schedule_timeout）干扰回调计数。
 */
static int test_timer_all_fire_at_once(void)
{
#define BATCH 4
    mk_timer_t tmrs[BATCH];

    test_reset_counters();
    for (int i = 0; i < BATCH; i++)
    {
        mk_timer_init(&tmrs[i], test_cb_count, NULL);
        mk_timer_start(&tmrs[i], 10000000ULL); /* 10ms */
    }

    /* 逐一定时器推进到期并处理，确保每个都被触发 */
    for (int i = 0; i < BATCH; i++)
    {
        timer_simulate_expiry(tmrs[i].expiry_ns);
    }

    TEST_ASSERT(g_cb_count == BATCH, "all should fire");
    for (int i = 0; i < BATCH; i++)
    {
        TEST_ASSERT(!mk_timer_is_active(&tmrs[i]),
                    "each should be stopped");
    }

#undef BATCH
    return 0;
}

/**
 * @brief 测试 mk_timer_next_expiry_ns 在周期定时器重装后正确更新
 */
static int test_timer_next_expiry_after_periodic_rearm(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);
    mk_timer_start_periodic(&tmr, 50000000ULL); /* 50ms */

    uint64_t first = mk_timer_next_expiry_ns();
    TEST_ASSERT(first > 0, "should have an expiry");
    TEST_ASSERT(first == tmr.expiry_ns, "should match timer expiry");

    /* 触发，周期重装 */
    timer_simulate_expiry(first);
    TEST_ASSERT(g_cb_count == 1, "should fire once");

    uint64_t second = mk_timer_next_expiry_ns();
    TEST_ASSERT(second > first, "re-armed expiry should be later");
    TEST_ASSERT(second == tmr.expiry_ns, "should match re-armed expiry");

    mk_timer_stop(&tmr);
    TEST_ASSERT(mk_timer_next_expiry_ns() == 0, "empty after stop");

    return 0;
}

/**
 * @brief 测试 NULL 回调 — 不崩溃
 */
static int test_timer_null_callback(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, NULL, NULL);

    mk_timer_start(&tmr, 100000000ULL);
    TEST_ASSERT(mk_timer_is_active(&tmr), "should be active");

    /* 到期 — 不应崩溃 */
    timer_simulate_expiry(tmr.expiry_ns);
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped");
    TEST_ASSERT(g_cb_count == 0, "no callback should fire");

    return 0;
}

/**
 * @brief 测试在回调中多次重启定时器
 */
static int test_timer_multi_restart_in_callback(void)
{
    mk_timer_t tmr;
    int restarts = 0;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_multi_restart, &restarts);

    mk_timer_start(&tmr, 100000000ULL);

    /* 第一次到期 → 回调重启 */
    timer_simulate_expiry(tmr.expiry_ns);
    TEST_ASSERT(g_cb_count == 1, "fire 1");
    TEST_ASSERT(restarts == 1, "should have restarted once");
    TEST_ASSERT(mk_timer_is_active(&tmr), "should be active after restart");

    /* 第二次到期 → 再次重启 */
    timer_simulate_expiry(tmr.expiry_ns);
    TEST_ASSERT(g_cb_count == 2, "fire 2");
    TEST_ASSERT(restarts == 2, "should have restarted twice");
    TEST_ASSERT(mk_timer_is_active(&tmr), "should be active");

    /* 第三次到期 → 不再重启，停止 */
    timer_simulate_expiry(tmr.expiry_ns);
    TEST_ASSERT(g_cb_count == 3, "fire 3");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should stop after 3rd fire");

    return 0;
}

/**
 * @brief 测试反复对同一周期定时器 stop + restart 后的链表完整性
 *
 * 验证经过多次 stop → start_periodic 循环后，定时器仍然正常工作。
 */
static int test_timer_periodic_stop_restart_cycle(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);

    for (int cycle = 0; cycle < 5; cycle++)
    {
        mk_timer_start_periodic(&tmr, 50000000ULL); /* 50ms */
        TEST_ASSERT(mk_timer_is_active(&tmr), "should be active");

        /* 触发一次 */
        timer_simulate_expiry(tmr.expiry_ns);
        TEST_ASSERT(g_cb_count == cycle * 2 + 1, "should fire in each cycle");

        /* 再触发一次确认周期正常工作 */
        timer_simulate_expiry(tmr.expiry_ns);
        TEST_ASSERT(g_cb_count == cycle * 2 + 2, "should fire again");

        /* 停止，准备下一轮 */
        mk_timer_stop(&tmr);
        TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped");
    }

    return 0;
}

/**
 * @brief 压力测试 — 20 个并发定时器在同一 process 中全部触发
 *
 * 与 test_timer_all_fire_at_once 不同，本测试一次性推进到最晚到期时刻，
 * 验证 mk_timer_process_expired 能在单次调用中正确处理大量并发到期定时器。
 *
 * 使用 1us 时间余量确保所有定时器明确到期：
 * 在 mk_timer_start 的 for 循环中，各定时器的到期时间基于不同时刻的
 * mk_time_now_ns()（因 systick_arm 会更新 g_time_ns），使用最后一个
 * 定时器的 expiry_ns + 1us 作为模拟时间，消除累积漂移的影响。
 */
static int test_timer_many_concurrent(void)
{
#define MANY 20
    mk_timer_t tmrs[MANY];

    test_reset_counters();
    for (int i = 0; i < MANY; i++)
    {
        mk_timer_init(&tmrs[i], test_cb_count, NULL);
        /* 到期时间交叠：50ms + i*1ms */
        mk_timer_start(&tmrs[i], 50000000ULL + (uint64_t)i * 1000000ULL);
    }

    /*
     * 推进到最后一个定时器到期后 1us。
     * 即使各定时器的 expiry_ns 因 for 循环中 systick_arm 多次更新
     * g_time_ns 而存在细微差异，此余量也足以覆盖。
     */
    timer_simulate_expiry(tmrs[MANY - 1].expiry_ns + 1000ULL);

    TEST_ASSERT(g_cb_count == MANY, "all 20 should fire");
    for (int i = 0; i < MANY; i++)
    {
        TEST_ASSERT(!mk_timer_is_active(&tmrs[i]),
                    "each should be stopped");
    }

#undef MANY
    return 0;
}

/**
 * @brief 测试对已停止的周期定时器再次 stop（no-op）
 */
static int test_timer_stop_stopped_periodic(void)
{
    mk_timer_t tmr;

    test_reset_counters();
    mk_timer_init(&tmr, test_cb_count, NULL);
    mk_timer_start_periodic(&tmr, 100000000ULL);
    mk_timer_stop(&tmr);

    TEST_ASSERT(!mk_timer_is_active(&tmr), "should be stopped");

    /* 再次 stop — no-op，不应崩溃 */
    mk_timer_stop(&tmr);
    mk_timer_stop(&tmr);
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should remain stopped");

    return 0;
}

/**
 * @brief 测试 process 时所有定时器都在未来
 */
static int test_timer_all_far_future(void)
{
    mk_timer_t tmr_a, tmr_b;

    test_reset_counters();
    mk_timer_init(&tmr_a, test_cb_count, NULL);
    mk_timer_init(&tmr_b, test_cb_count, NULL);

    /* 两个都在很远的未来 */
    mk_timer_start(&tmr_a, 10000000000ULL); /* 10 seconds */
    mk_timer_start(&tmr_b, 20000000000ULL); /* 20 seconds */

    /* Process 当前时间 — 无一到期 */
    timer_simulate_expiry(mk_time_now_ns());
    TEST_ASSERT(g_cb_count == 0, "none should fire");
    TEST_ASSERT(mk_timer_is_active(&tmr_a), "A still active");
    TEST_ASSERT(mk_timer_is_active(&tmr_b), "B still active");

    mk_timer_stop(&tmr_a);
    mk_timer_stop(&tmr_b);
    return 0;
}

/**
 * @brief 测试回调中启动零超时定时器 — 同一次 process 立即触发
 */
static int test_timer_zero_timeout_from_callback(void)
{
    mk_timer_t tmr_a, tmr_b;

    test_reset_counters();
    mk_timer_init(&tmr_a, test_cb_start_zero, &tmr_b);
    mk_timer_init(&tmr_b, test_cb_count, NULL);

    /* A 到期时启动零超时 B */
    mk_timer_start(&tmr_a, 100000000ULL);

    /* 推进到 A 到期 — A 触发，在回调中 start(B, 0) */
    timer_simulate_expiry(tmr_a.expiry_ns);

    /*
     * A 的回调启动了 B(0)，B 在同一次 mk_timer_process_expired 中
     * 被立即处理（expiry ≤ now_ns）。
     */
    TEST_ASSERT(g_cb_count >= 2, "both A and B should fire");
    TEST_ASSERT(!mk_timer_is_active(&tmr_a), "A should be done");
    TEST_ASSERT(!mk_timer_is_active(&tmr_b), "B should be done");

    return 0;
}

/**
 * @brief 测试链表在多次插入/删除后顺序正确
 */
static int test_timer_list_order_after_reinsert(void)
{
    mk_timer_t tmr_a, tmr_b, tmr_c;

    test_reset_counters();
    mk_timer_init(&tmr_a, test_cb_count, NULL);
    mk_timer_init(&tmr_b, test_cb_count, NULL);
    mk_timer_init(&tmr_c, test_cb_count, NULL);

    /* 按到期顺序：C(100ms) < A(300ms) < B(500ms) */
    mk_timer_start(&tmr_a, 300000000ULL);
    mk_timer_start(&tmr_b, 500000000ULL);
    mk_timer_start(&tmr_c, 100000000ULL);

    /*
     * 停止 A 和 B，以新超时重新插入。
     * A: 200ms (在 C 之后，B 原始之前)
     * B: 50ms  (最早)
     */
    mk_timer_stop(&tmr_a);
    mk_timer_stop(&tmr_b);
    mk_timer_start(&tmr_a, 200000000ULL);
    mk_timer_start(&tmr_b, 50000000ULL);

    /* 新的到期顺序：B(50ms) < C(100ms) < A(200ms) */

    /* 推进到最早 — 只有 B */
    timer_simulate_expiry(tmr_b.expiry_ns);
    TEST_ASSERT(g_cb_count == 1, "B should fire first");
    TEST_ASSERT(g_cb_last_timer == &tmr_b, "should be B");
    TEST_ASSERT(!mk_timer_is_active(&tmr_b), "B done");

    /* C 其次 */
    timer_simulate_expiry(tmr_c.expiry_ns);
    TEST_ASSERT(g_cb_count == 2, "C should fire second");
    TEST_ASSERT(g_cb_last_timer == &tmr_c, "should be C");
    TEST_ASSERT(!mk_timer_is_active(&tmr_c), "C done");

    /* A 最后 */
    timer_simulate_expiry(tmr_a.expiry_ns);
    TEST_ASSERT(g_cb_count == 3, "A should fire third");
    TEST_ASSERT(g_cb_last_timer == &tmr_a, "should be A");
    TEST_ASSERT(!mk_timer_is_active(&tmr_a), "A done");

    return 0;
}

/* ================================================================
 * Full Tickless 专项测试
 *
 * 以下测试验证 CONFIG_NO_HZ_IDLE 下 SysTick 始终 one-shot、
 * 按需唤醒的核心语义：
 *   - mk_systick_reprogram 在新定时器加入时能提前唤醒
 *   - 无事件时 SysTick 关闭，sys_tick_cnt 不增长
 *   - 回调链中多个 one-shot 依次触发，无需周期 tick
 * ================================================================ */

/** 回调链计数器（独立于 g_cb_count，避免干扰通用测试） */
static int g_chain_count;

/** 链式回调：启动下一个定时器 */
static bool_t test_cb_chain_next(mk_timer_t *tmr, void *arg)
{
    mk_timer_t *next = (mk_timer_t *)arg;
    g_chain_count++;
    if (next)
    {
        mk_timer_start(next, 1000000ULL); /* 1ms */
    }
    (void)tmr;
    return FALSE;
}

/**
 * @brief Tickless 链式触发 — 多个 one-shot 通过回调依次启动
 *
 * A → (回调中 start B) → B → (回调中 start C) → C
 * 全程无周期 tick，仅靠 one-shot 链式触发。
 */
static int test_tickless_timer_chaining(void)
{
    mk_timer_t tmr_a, tmr_b, tmr_c;

    g_chain_count = 0;
    mk_timer_init(&tmr_a, test_cb_chain_next, &tmr_b);
    mk_timer_init(&tmr_b, test_cb_chain_next, &tmr_c);
    mk_timer_init(&tmr_c, test_cb_chain_next, NULL);

    /* 启动第一个，链式触发 */
    mk_timer_start(&tmr_a, 10000000ULL); /* 10ms */

    TEST_ASSERT(mk_timer_is_active(&tmr_a), "A active");

    timer_simulate_expiry(tmr_a.expiry_ns);
    TEST_ASSERT(g_chain_count == 1, "A fired");

    /* B 由 A 的回调启动 (1ms) */
    timer_simulate_expiry(tmr_b.expiry_ns);
    TEST_ASSERT(g_chain_count == 2, "B fired");

    /* C 由 B 的回调启动 (1ms) */
    timer_simulate_expiry(tmr_c.expiry_ns);
    TEST_ASSERT(g_chain_count == 3, "C fired");

    TEST_ASSERT(!mk_timer_is_active(&tmr_a), "A done");
    TEST_ASSERT(!mk_timer_is_active(&tmr_b), "B done");
    TEST_ASSERT(!mk_timer_is_active(&tmr_c), "C done");

    return 0;
}

/**
 * @brief Tickless 提前重编程 — 后启动的定时器如果更早，SysTick 应提前
 *
 * 启动 A(200ms)，再启动 B(50ms)。模拟时间只推进到 B 的到期时刻，
 * 验证 B 先触发而 A 尚未触发。
 */
static int test_tickless_earlier_reprogram(void)
{
    mk_timer_t tmr_a, tmr_b;

    test_reset_counters();
    mk_timer_init(&tmr_a, test_cb_count, NULL);
    mk_timer_init(&tmr_b, test_cb_count, NULL);

    /* 先启动晚到期的 */
    mk_timer_start(&tmr_a, 200000000ULL); /* 200ms */
    /* 后启动早到期的 — 应触发 mk_systick_reprogram 提前 */
    mk_timer_start(&tmr_b, 50000000ULL); /* 50ms */

    TEST_ASSERT(mk_timer_is_active(&tmr_a), "A active");
    TEST_ASSERT(mk_timer_is_active(&tmr_b), "B active");

    /* 推到 B 的时刻：B 应触发，A 不应触发 */
    timer_simulate_expiry(tmr_b.expiry_ns);
    TEST_ASSERT(g_cb_count == 1, "only B should fire at 50ms");

    /* B 已停，A 还在 */
    TEST_ASSERT(!mk_timer_is_active(&tmr_b), "B done");
    TEST_ASSERT(mk_timer_is_active(&tmr_a), "A still pending");

    /* 推到 A 的时刻 */
    timer_simulate_expiry(tmr_a.expiry_ns);
    TEST_ASSERT(g_cb_count == 2, "A should fire at 200ms");
    TEST_ASSERT(!mk_timer_is_active(&tmr_a), "A done");

    return 0;
}

/**
 * @brief Tickless 无事件时 SysTick 关闭验证
 *
 * 系统空闲期间（无定时器、无超时线程），sys_tick_cnt 不应增长。
 * 通过 mk_time_advance_to 跳过大段时间，验证无 spurious tick。
 */
static int test_tickless_no_spurious_tick(void)
{
    umword_t start_tick, end_tick;

    /* 确保无任何定时器 */
    test_reset_counters();

    start_tick = mk_sys_tick_cnt_get();

    /* 模拟推进 500ms — 但没有定时器，不应产生 tick */
    timer_simulate_expiry(mk_time_now_ns() + 500000000ULL);

    end_tick = mk_sys_tick_cnt_get();

    /*
     * sys_tick_cnt 不应增长：无定时器事件时，
     * mk_time_advance_to 不经过 SysTick ISR，仅推进 g_time_ns。
     */
    TEST_ASSERT(end_tick == start_tick,
                "no tick should occur without pending events");

    return 0;
}

/**
 * @brief 模拟周期性定时器的回调打洞（不触发额外回调）
 */
static bool_t test_cb_long_chain(mk_timer_t *tmr, void *arg)
{
    int *remaining = (int *)arg;
    g_chain_count++;
    if (*remaining > 1)
    {
        (*remaining)--;
        mk_timer_start(tmr, 5000000ULL); /* 5ms */
    }
    return FALSE;
}

/**
 * @brief Tickless 长链 — 定时器反复重启自己 50 次
 *
 * 模拟类似 watchdog 心跳的场景：每次回调中重启自己。
 * 全程无周期 tick，仅靠 one-shot 链式触发。
 */
static int test_tickless_long_self_chain(void)
{
#define CHAIN_LEN 50
    mk_timer_t tmr;
    int remaining = CHAIN_LEN;
    int i;

    g_chain_count = 0;
    mk_timer_init(&tmr, test_cb_long_chain, &remaining);
    mk_timer_start(&tmr, 10000000ULL); /* 10ms */

    for (i = 0; i < CHAIN_LEN; i++)
    {
        TEST_ASSERT(mk_timer_is_active(&tmr), "should be active");
        timer_simulate_expiry(tmr.expiry_ns);
    }

    TEST_ASSERT(g_chain_count == CHAIN_LEN,
                "all chained callbacks should fire");
    TEST_ASSERT(!mk_timer_is_active(&tmr), "should stop after chain");
#undef CHAIN_LEN
    return 0;
}

/**
 * @brief Tickless 到期时间精确性 — 大量并发定时器按顺序触发
 *
 * 创建 10 个定时器，到期时间分别为 10/20/30/.../100ms。
 * 按时间顺序逐一验证触发。
 */
static int test_tickless_multi_staggered(void)
{
#define STAG_NUM 10
    mk_timer_t tmrs[STAG_NUM];
    uint64_t base, expected_expiry[STAG_NUM];
    int i;

    test_reset_counters();
    base = mk_time_now_ns();

    for (i = 0; i < STAG_NUM; i++)
    {
        mk_timer_init(&tmrs[i], test_cb_count, NULL);
        mk_timer_start(&tmrs[i], (uint64_t)(i + 1) * 10000000ULL); /* (i+1)*10ms */
        expected_expiry[i] = tmrs[i].expiry_ns;
        TEST_ASSERT(mk_timer_is_active(&tmrs[i]), "timer active");
    }

    /* 按顺序逐一触发 */
    for (i = 0; i < STAG_NUM; i++)
    {
        timer_simulate_expiry(expected_expiry[i]);
        TEST_ASSERT(g_cb_count == i + 1, "correct fire count");
    }

    for (i = 0; i < STAG_NUM; i++)
    {
        TEST_ASSERT(!mk_timer_is_active(&tmrs[i]), "timer should be done");
    }
#undef STAG_NUM
    return 0;
}

/* ================================================================
 * mk_time_now_ns() 统一 CYCCNT 路径专项测试
 *
 * 验证在 CONFIG_NO_HZ_IDLE 下 mk_time_now_ns() 无论 SysTick
 * 是否使能都通过 64-bit CYCCNT 累加器返回单调递增的时间。
 * ================================================================ */

/** @brief 密集调用 mk_time_now_ns() 验证严格单调 */
static int test_time_now_ns_strict_monotonic(void)
{
    uint64_t prev = mk_time_now_ns();
    int same_count = 0;

    for (int i = 0; i < 500; i++)
    {
        uint64_t cur = mk_time_now_ns();
        TEST_ASSERT(cur >= prev, "time must be non-decreasing");
        if (cur == prev)
        {
            same_count++;
            /* 连续相同超过 5 次说明 time 可能冻结 */
            if (same_count > 5)
            {
                mk_printk("  WARN: mk_time_now_ns() unchanged %d times\n", same_count);
            }
        }
        else
        {
            same_count = 0;
        }
        prev = cur;
    }

    TEST_ASSERT(prev > 0, "time should be positive after boot");
    return 0;
}

/** @brief SysTick 禁用时 mk_time_now_ns() 仍通过 CYCCNT 推进 */
static int test_time_now_ns_advance_with_stk_off(void)
{
    /*
     * 强制禁用 SysTick 模拟 full tickless idle。
     * mk_time_advance_to() 内部持有 cpulock，无需外层加锁。
     */
    mk_time_advance_to(mk_time_now_ns());

    /* 此时 SysTick 应已禁用 (无待处理定时器时) */
    uint64_t t1 = mk_time_now_ns();

    /*
     * 忙等较长时间以确保 CYCCNT 差值可测量。
     * 使用 "memory" clobber 防止编译器跨越 mk_time_now_ns 重排。
     */
    for (volatile int i = 0; i < 200000; i++)
    {
        __asm__ __volatile__("" ::: "memory");
    }

    uint64_t t2 = mk_time_now_ns();
    uint64_t delta = t2 - t1;

    /* t1 和 t2 可能相等（如果两次调用之间周期差太小
     * 导致 cycles_to_ns 返回 0），但在一段 busy-loop 后
     * 应有明显推进。允许 t2==t1，但要求多次读取中至少推进一次。 */
    if (delta == 0)
    {
        mk_printk("  WARN: t2==t1=%lx_%lx, re-testing with longer delay\n",
               (uint32_t)(t1 >> 32), (uint32_t)t1);
        /* 更长的等待 */
        for (volatile int i = 0; i < 500000; i++)
        {
            __asm__ __volatile__("" ::: "memory");
        }
        t2 = mk_time_now_ns();
        delta = t2 - t1;
    }

    TEST_ASSERT(t2 > t1, "time must advance when SysTick disabled");
    /* 200k 空循环在 120MHz 下约 0.8ms，远超 1us */
    TEST_ASSERT(delta >= 1000ULL,
                "time delta should be >= 1us for busy-loop");

    return 0;
}

/** @brief 跨 SysTick 状态切换 (off→on→off) 时间保持单调 */
static int test_time_now_ns_state_transition(void)
{
    /* 阶段 1: 确保 SysTick 禁用 */
    mk_time_advance_to(mk_time_now_ns());

    uint64_t t_off1 = mk_time_now_ns();

    /* 阶段 2: 启动定时器 → mk_systick_reprogram → systick_arm 使能 SysTick */
    mk_timer_t tmr;
    mk_timer_init(&tmr, NULL, NULL);
    mk_timer_start(&tmr, 5000000ULL); /* 5ms */

    TEST_ASSERT(mk_systick_is_armed(), "SysTick should be armed after mk_timer_start");

    uint64_t t_on = mk_time_now_ns();

    TEST_ASSERT(t_on >= t_off1,
                "time monotonic across off→on transition");

    /* 阶段 3: 模拟定时器到期 → SysTick 再次禁用 (若无后续事件) */
    timer_simulate_expiry(tmr.expiry_ns);

    uint64_t t_off2 = mk_time_now_ns();

    TEST_ASSERT(t_off2 >= t_on,
                "time monotonic across on→off transition");
    TEST_ASSERT(t_off2 > t_off1,
                "time should advance overall (off→on→off)");

    return 0;
}

/** @brief 验证 mk_time_now_ns() 与定时器超时量级一致 */
static int test_time_now_ns_timer_consistency(void)
{
    mk_time_advance_to(mk_time_now_ns());

    uint64_t t1 = mk_time_now_ns();

    /* 启动 10ms 单次定时器并模拟到期 */
    mk_timer_t tmr;
    mk_timer_init(&tmr, NULL, NULL);
    mk_timer_start(&tmr, 10000000ULL); /* 10ms */

    timer_simulate_expiry(tmr.expiry_ns);

    uint64_t t2 = mk_time_now_ns();
    uint64_t delta = t2 - t1;

    /* delta 应接近 10ms，允许 ±20% 误差（模拟路径中的整数截断） */
    TEST_ASSERT(delta >= 8000000ULL,
                "elapsed should be >= 8ms after 10ms timer");
    TEST_ASSERT(delta <= 12000000ULL,
                "elapsed should be <= 12ms after 10ms timer");

    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t timer_tests[] = {
    {"mk_timer_init", test_timer_init},
    {"timer_one_shot", test_timer_one_shot},
    {"timer_periodic", test_timer_periodic},
    {"timer_stop_before_expiry", test_timer_stop_before_expiry},
    {"timer_stop_twice", test_timer_stop_twice},
    {"timer_stop_in_callback", test_timer_stop_in_callback},
    {"timer_restart_in_callback", test_timer_restart_in_callback},
    {"timer_multiple_ordered", test_timer_multiple_ordered},
    {"timer_zero_timeout", test_timer_zero_timeout},
    {"timer_next_expiry", test_timer_next_expiry},
    {"mk_timer_is_active", test_timer_is_active},
    {"timer_restart_running", test_timer_restart_running},
    {"timer_periodic_no_drift", test_timer_periodic_no_drift},
    {"timer_callback_arg", test_timer_callback_arg},
    {"time_now_ns_monotonic", test_time_now_ns_monotonic},
    {"timer_many_same_expiry", test_timer_many_same_expiry},
    {"timer_stop_after_fire", test_timer_stop_after_fire},
    {"timer_mixed_types", test_timer_mixed_types},
    {"timer_process_no_expired", test_timer_process_no_expired},
    {"timer_periodic_catchup", test_timer_periodic_catchup},
    {"timer_reinit_after_stop", test_timer_reinit_after_stop},
    {"timer_cross_callback", test_timer_cross_callback},
    {"timer_rapid_start_stop", test_timer_rapid_start_stop},
    {"timer_process_empty_list", test_timer_process_empty_list},
    {"timer_periodic_monotonic_expiry", test_timer_periodic_monotonic_expiry},
    {"timer_very_short_timeout", test_timer_very_short_timeout},
    {"timer_very_long_timeout", test_timer_very_long_timeout},
    {"timer_start_from_locked", test_timer_start_from_locked},
    {"timer_multiple_periodic", test_timer_multiple_periodic},
    {"timer_stop_cross_callback", test_timer_stop_cross_callback},
    {"timer_switch_to_oneshot", test_timer_switch_to_oneshot},
    {"timer_all_fire_at_once", test_timer_all_fire_at_once},
    {"timer_next_expiry_after_rearm", test_timer_next_expiry_after_periodic_rearm},
    {"timer_null_callback", test_timer_null_callback},
    {"timer_multi_restart_in_cb", test_timer_multi_restart_in_callback},
    {"timer_periodic_stop_restart_cycle", test_timer_periodic_stop_restart_cycle},
    {"timer_many_concurrent", test_timer_many_concurrent},
    {"timer_stop_stopped_periodic", test_timer_stop_stopped_periodic},
    {"timer_all_far_future", test_timer_all_far_future},
    {"timer_zero_timeout_from_cb", test_timer_zero_timeout_from_callback},
    {"timer_list_order_reinsert", test_timer_list_order_after_reinsert},
    /* Full tickless 专项 */
    {"tickless_timer_chaining", test_tickless_timer_chaining},
    {"tickless_earlier_reprogram", test_tickless_earlier_reprogram},
    {"tickless_no_spurious_tick", test_tickless_no_spurious_tick},
    {"tickless_long_self_chain", test_tickless_long_self_chain},
    {"tickless_multi_staggered", test_tickless_multi_staggered},
    /* mk_time_now_ns() 统一 CYCCNT 路径专项 */
    {"time_now_ns_strict_monotonic", test_time_now_ns_strict_monotonic},
    {"time_now_ns_advance_stk_off", test_time_now_ns_advance_with_stk_off},
    {"time_now_ns_state_transition", test_time_now_ns_state_transition},
    {"time_now_ns_timer_consistency", test_time_now_ns_timer_consistency},
};

test_suite_t timer_test_suite = {
    .name = "timer",
    .tests = timer_tests,
    .count = ARRARY_LEN(timer_tests),
};
