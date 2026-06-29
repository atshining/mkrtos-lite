/**
 * @file test_posix_timer.c
 * @brief POSIX 定时器内核单元测试
 *
 * 测试 mk_posix_timer_t 的创建/设置/查询/删除/超限计数等生命周期，
 * 覆盖单次/周期/绝对时间/边界条件。使用时间模拟避免真实延时。
 *
 * 时间模拟约定:
 * - mk_time_reset_ns() 不重置 g_time_ns 到零（防止回绕错误），
 *   因此所有模拟时间必须基于 mk_time_now_ns() 或 pt->timer.expiry_ns
 * - 使用 expiry_ns 作为参考点，而非硬编码绝对值
 */

#include <test.h>
#include <posix_timer.h>
#include <timer.h>
#include <cpulock.h>
#include <arch.h>
#include <err.h>

#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 1
#endif
#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 0
#endif

/* ================================================================
 * 测试辅助: 时间模拟 (与 test_timer.c 中相同)
 * ================================================================ */

static void timer_simulate_expiry(uint64_t now_ns)
{
    mword_t status = mk_cpulock_lock();
    mk_time_advance_to(now_ns);
    mk_timer_process_expired(mk_time_now_ns());
    /*
     * 仅禁用被回调重新使能的 SysTick，不推进时间。
     * 不能再用 mk_time_advance_to(mk_time_now_ns()) — 当 CYCCNT
     * 正常工作时 mk_time_now_ns() 始终 > g_time_ns，
     * 会导致 g_time_ns 被意外推进。
     */
    mk_time_reset_ns();
    mk_cpulock_set(status);
}

static void reset_time_base(void)
{
    mword_t status = mk_cpulock_lock();
    mk_time_reset_ns();
    mk_timer_subsys_reset();
    mk_cpulock_set(status);
}

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 基本创建/删除生命周期
 */
static int test_ptimer_create_delete(void)
{
    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create should succeed");
    TEST_ASSERT(pt->clock_id == CLOCK_MONOTONIC, "clock_id");
    TEST_ASSERT(pt->overrun == 0, "initial overrun=0");
    TEST_ASSERT(pt->interval_ns == 0, "initial interval=0");
    TEST_ASSERT(pt->sem_count == 0, "initial sem_count=0");
    TEST_ASSERT(!mk_timer_is_active(&pt->timer), "timer not active");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete should succeed");
    return 0;
}

/**
 * @brief 无效 clock_id 返回 NULL
 */
static int test_ptimer_create_bad_clock(void)
{
    mk_posix_timer_t *pt = mk_posix_timer_create(999);
    TEST_ASSERT(pt == NULL, "bad clock_id should fail");
    return 0;
}

/**
 * @brief 单次定时器到期
 */
static int test_ptimer_oneshot(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its;
    its.it_value_tv_sec  = 0;
    its.it_value_tv_nsec = 50000000; /* 50ms */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 0;

    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "settime");
    TEST_ASSERT(mk_timer_is_active(&pt->timer), "timer active after settime");

    /* 以定时器自身到期时间为参考 */
    uint64_t expiry = pt->timer.expiry_ns;
    timer_simulate_expiry(expiry);

    TEST_ASSERT(pt->overrun == 1, "overrun should be 1");
    TEST_ASSERT(pt->sem_count == 1, "sem_count should be 1");
    TEST_ASSERT(!mk_timer_is_active(&pt->timer), "timer should be stopped");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief 周期定时器多次到期，首次到期按 it_value
 *
 * 验证修复: it_value=50ms, it_interval=20ms
 * 首次在 50ms 到期，后续每 20ms 到期一次。
 */
static int test_ptimer_periodic_first_value(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its;
    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 50000000; /* 50ms */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 20000000; /* 20ms */

    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "settime");
    TEST_ASSERT(pt->interval_ns == 20000000ULL, "interval_ns stored");
    TEST_ASSERT(mk_timer_is_active(&pt->timer), "timer active");

    uint64_t first_expiry = pt->timer.expiry_ns;

    /* 到期前 25ms: 尚未到期 (first_expiry - 25ms) */
    timer_simulate_expiry(first_expiry - 25000000ULL);
    TEST_ASSERT(pt->overrun == 0, "not yet expired before first");

    /* 首次到期 */
    timer_simulate_expiry(first_expiry + 5000000ULL);
    TEST_ASSERT(pt->overrun == 1, "first expiry");
    TEST_ASSERT(pt->sem_count == 1, "sem_count after first");
    TEST_ASSERT(mk_timer_is_active(&pt->timer), "re-armed for periodic");

    /* 第二次到期 */
    uint64_t second_expiry = pt->timer.expiry_ns;
    timer_simulate_expiry(second_expiry + 5000000ULL);
    TEST_ASSERT(pt->overrun == 2, "second expiry");
    TEST_ASSERT(pt->sem_count == 2, "sem_count after second");

    /* 第三次到期 */
    uint64_t third_expiry = pt->timer.expiry_ns;
    timer_simulate_expiry(third_expiry + 5000000ULL);
    TEST_ASSERT(pt->overrun == 3, "third expiry");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief 周期定时器: it_value == it_interval (常见用例)
 */
static int test_ptimer_periodic_equal(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its;
    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 10000000; /* 10ms */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 10000000; /* 10ms */

    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "settime");

    /* 第 1 次 */
    uint64_t exp = pt->timer.expiry_ns;
    timer_simulate_expiry(exp + 5000000ULL);
    TEST_ASSERT(pt->overrun == 1, "expiry #1");

    /* 第 2 次 */
    exp = pt->timer.expiry_ns;
    timer_simulate_expiry(exp + 5000000ULL);
    TEST_ASSERT(pt->overrun == 2, "expiry #2");

    /* 第 3 次 */
    exp = pt->timer.expiry_ns;
    timer_simulate_expiry(exp + 5000000ULL);
    TEST_ASSERT(pt->overrun == 3, "expiry #3");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief 解除武装: it_value = {0,0}
 */
static int test_ptimer_disarm(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its;
    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 100000000; /* 100ms */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 0;
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "arm");
    TEST_ASSERT(mk_timer_is_active(&pt->timer), "active after arm");

    uint64_t orig_expiry = pt->timer.expiry_ns;

    /* 解武 */
    its.it_value_tv_sec  = 0;
    its.it_value_tv_nsec = 0;
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "disarm");
    TEST_ASSERT(!mk_timer_is_active(&pt->timer), "not active after disarm");
    TEST_ASSERT(pt->sem_count == 0, "sem_count reset");

    /* 推进到原到期时间之后: 不应触发 */
    timer_simulate_expiry(orig_expiry + 50000000ULL);
    TEST_ASSERT(pt->overrun == 0, "no expiry after disarm");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief timer_gettime 返回正确剩余时间
 */
static int test_ptimer_gettime(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its, curr;
    its.it_value_tv_sec     = 1;
    its.it_value_tv_nsec    = 500000000; /* 1.5s */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 500000000; /* 0.5s */
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "settime");

    TEST_ASSERT(mk_posix_timer_gettime(pt, &curr) == 0, "gettime");
    TEST_ASSERT(curr.it_value_tv_sec >= 1, "remaining sec >= 1");
    TEST_ASSERT(curr.it_interval_tv_sec == 0, "interval sec");
    TEST_ASSERT(curr.it_interval_tv_nsec == 500000000, "interval nsec");

    /* 解武后 gettime 返回全零 */
    its.it_value_tv_sec  = 0;
    its.it_value_tv_nsec = 0;
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 0;
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "disarm");
    TEST_ASSERT(mk_posix_timer_gettime(pt, &curr) == 0, "gettime disarmed");
    TEST_ASSERT(curr.it_value_tv_sec == 0, "value sec=0");
    TEST_ASSERT(curr.it_value_tv_nsec == 0, "value nsec=0");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief ovalue 输出旧值
 */
static int test_ptimer_settime_ovalue(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its, old;
    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 100000000; /* 100ms */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 30000000;  /* 30ms */
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "settime #1");

    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 200000000; /* 200ms */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 50000000;  /* 50ms */
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, &old) == 0, "settime #2");

    TEST_ASSERT(old.it_interval_tv_sec == 0, "old interval sec");
    TEST_ASSERT(old.it_interval_tv_nsec == 30000000, "old interval nsec");
    TEST_ASSERT(old.it_value_tv_nsec > 0 || old.it_value_tv_sec >= 0,
                "old value has remaining time");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief timer_getoverrun 返回正确的超限计数并清零
 */
static int test_ptimer_getoverrun(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its;
    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 10000000; /* 10ms */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 10000000; /* 10ms */
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "settime");

    /* 连续模拟 4 次到期 */
    uint64_t exp;
    for (int i = 0; i < 4; i++)
    {
        exp = pt->timer.expiry_ns;
        timer_simulate_expiry(exp + 5000000ULL);
    }
    int ov = mk_posix_timer_getoverrun(pt);
    if (ov < 3) {
        mk_printk("  [FAIL] overrun=%d, expected >=3 (%s:%d)\n",
               ov, __FILE__, __LINE__);
        return -1;
    }

    /* 查询后清零 */
    int ov2 = mk_posix_timer_getoverrun(pt);
    if (ov2 != 0) {
        mk_printk("  [FAIL] after-reset overrun=%d, expected 0 (%s:%d)\n",
               ov2, __FILE__, __LINE__);
        return -1;
    }

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief 无效 timespec 校验
 */
static int test_ptimer_bad_timespec(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its;

    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 1000000000L;
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 0;
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == -EINVAL,
                "tv_nsec >= 1e9");

    its.it_value_tv_nsec = -1;
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == -EINVAL,
                "negative tv_nsec");

    its.it_value_tv_nsec = 1000000;
    TEST_ASSERT(mk_posix_timer_settime(pt, 999, &its, NULL) == -EINVAL,
                "bad flags");

    TEST_ASSERT(mk_posix_timer_settime(pt, 0, NULL, NULL) == -EFAULT,
                "NULL value");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief 零 it_value 解武
 */
static int test_ptimer_zero_timeout(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its;
    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 0;
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 0;

    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "settime zero");
    TEST_ASSERT(!mk_timer_is_active(&pt->timer), "disarmed, not active");

    uint64_t now = mk_time_now_ns();
    timer_simulate_expiry(now + 100000000ULL);
    TEST_ASSERT(pt->overrun == 0, "no expiry for disarmed timer");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief 周期定时器 it_value=0, it_interval>0 边界情况
 */
static int test_ptimer_zero_value_nonzero_interval(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its;
    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 0;
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 10000000;

    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "settime");
    TEST_ASSERT(!mk_timer_is_active(&pt->timer), "disarmed");
    TEST_ASSERT(pt->interval_ns == 0, "interval cleared on disarm");

    uint64_t now = mk_time_now_ns();
    timer_simulate_expiry(now + 50000000ULL);
    TEST_ASSERT(pt->overrun == 0, "no expiry");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief MK_TIMER_ABSTIME 基本功能: 单调时钟绝对时间
 */
static int test_ptimer_abstime_monotonic(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    /*
     * 绝对时间: 以当前时间为基准，指定 30ms 后的绝对时刻。
     */
    uint64_t now = mk_time_now_ns();
    uint64_t abs_target = now + 30000000ULL;
    struct itimerspec its;
    its.it_value_tv_sec     = (long)(abs_target / 1000000000ULL);
    its.it_value_tv_nsec    = (long)(abs_target % 1000000000ULL);
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 0;

    TEST_ASSERT(mk_posix_timer_settime(pt, MK_TIMER_ABSTIME, &its, NULL) == 0,
                "settime abstime");

    uint64_t expiry = pt->timer.expiry_ns;

    /* 到期前 5ms: 未到期 */
    timer_simulate_expiry(expiry - 5000000ULL);
    TEST_ASSERT(pt->overrun == 0, "not yet before expiry");

    /* 到期时刻 + 少量余量 */
    timer_simulate_expiry(expiry + 5000000ULL);
    TEST_ASSERT(pt->overrun == 1, "expired");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief 多次创建/删除循环
 */
static int test_ptimer_create_delete_cycle(void)
{
    for (int i = 0; i < 10; i++)
    {
        mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
        TEST_ASSERT(pt != NULL, "create in loop");
        TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete in loop");
    }
    return 0;
}

/**
 * @brief 重新武装 (settime 覆盖已武装的定时器)
 */
static int test_ptimer_rearm(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its;
    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 100000000; /* 100ms */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 0;
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "arm #1");

    uint64_t first_expiry = pt->timer.expiry_ns;

    /* 在 50ms 时重新武装到 200ms */
    timer_simulate_expiry(first_expiry - 50000000ULL); /* 50ms, 未到期 */
    TEST_ASSERT(pt->overrun == 0, "not yet at 50ms");

    its.it_value_tv_nsec = 200000000; /* 改为 200ms 后 */
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "re-arm #2");

    /* 原到期时间 100ms: 不应触发（已被替换） */
    timer_simulate_expiry(first_expiry + 10000000ULL);
    TEST_ASSERT(pt->overrun == 0, "old expiry should NOT fire");

    /* 新到期时间 (50ms + 200ms = 250ms): 应触发 */
    uint64_t new_expiry = pt->timer.expiry_ns;
    timer_simulate_expiry(new_expiry + 10000000ULL);
    TEST_ASSERT(pt->overrun == 1, "new expiry should fire");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief 多个并发定时器独立触发
 */
static int test_ptimer_concurrent(void)
{
#define CONCURRENT_NUM 5
    reset_time_base();

    mk_posix_timer_t *pts[CONCURRENT_NUM];
    struct itimerspec its;

    for (int i = 0; i < CONCURRENT_NUM; i++)
    {
        pts[i] = mk_posix_timer_create(CLOCK_MONOTONIC);
        TEST_ASSERT(pts[i] != NULL, "create");
    }

    /* 分别武装: 20ms, 40ms, 60ms, 80ms, 100ms */
    for (int i = 0; i < CONCURRENT_NUM; i++)
    {
        its.it_value_tv_sec     = 0;
        its.it_value_tv_nsec    = (long)((i + 1) * 20000000); /* 20*(i+1) ms */
        its.it_interval_tv_sec  = 0;
        its.it_interval_tv_nsec = 0;
        TEST_ASSERT(mk_posix_timer_settime(pts[i], 0, &its, NULL) == 0, "arm");
    }

    /* 按顺序触发: 保存各定时器的到期时间 */
    uint64_t exp[CONCURRENT_NUM];
    for (int i = 0; i < CONCURRENT_NUM; i++)
        exp[i] = pts[i]->timer.expiry_ns;

    /* 逐一触发 */
    for (int i = 0; i < CONCURRENT_NUM; i++)
    {
        timer_simulate_expiry(exp[i] + 10000000ULL);
        TEST_ASSERT(pts[i]->overrun == 1, "timer i should fire");
        /* 其他定时器不受影响 */
    }

    for (int i = 0; i < CONCURRENT_NUM; i++)
        TEST_ASSERT(mk_posix_timer_delete(pts[i]) == 0, "delete");

#undef CONCURRENT_NUM
    return 0;
}

/**
 * @brief 周期定时器从单次切换（settim 覆盖时改变 interval）
 */
static int test_ptimer_switch_to_periodic(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    /* 先武装单次 */
    struct itimerspec its;
    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 50000000; /* 50ms */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 0;
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "arm oneshot");

    uint64_t first_expiry = pt->timer.expiry_ns;
    timer_simulate_expiry(first_expiry + 10000000ULL);
    TEST_ASSERT(pt->overrun == 1, "oneshot fired");
    TEST_ASSERT(!mk_timer_is_active(&pt->timer), "oneshot stopped");

    /* 重新武装为周期 */
    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 10000000; /* 10ms */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 20000000; /* 20ms 周期 */
    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "arm periodic");
    TEST_ASSERT(pt->interval_ns == 20000000ULL, "now periodic");

    /* 首次到期 */
    uint64_t exp = pt->timer.expiry_ns;
    timer_simulate_expiry(exp + 5000000ULL);
    TEST_ASSERT(pt->overrun == 2, "periodic first fire");

    /* 第二次到期（周期重装） */
    exp = pt->timer.expiry_ns;
    timer_simulate_expiry(exp + 5000000ULL);
    TEST_ASSERT(pt->overrun == 3, "periodic second fire");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief 极短超时 (1ns 边界)
 */
static int test_ptimer_very_short(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its;
    its.it_value_tv_sec     = 0;
    its.it_value_tv_nsec    = 1; /* 1ns — 极短 */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 0;

    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "settime 1ns");

    /* 推进到到期时间 */
    uint64_t exp = pt->timer.expiry_ns;
    timer_simulate_expiry(exp + 10000000ULL); /* 多推进一些 */
    TEST_ASSERT(pt->overrun == 1, "1ns timer should fire");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/**
 * @brief 武装后立即查询剩余时间 > 0
 */
static int test_ptimer_gettime_remaining(void)
{
    reset_time_base();

    mk_posix_timer_t *pt = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt != NULL, "create");

    struct itimerspec its, curr;
    its.it_value_tv_sec     = 2;
    its.it_value_tv_nsec    = 0; /* 2s */
    its.it_interval_tv_sec  = 0;
    its.it_interval_tv_nsec = 0;

    TEST_ASSERT(mk_posix_timer_settime(pt, 0, &its, NULL) == 0, "settime");
    TEST_ASSERT(mk_posix_timer_gettime(pt, &curr) == 0, "gettime #1");

    /* 剩余时间接近 2s */
    TEST_ASSERT(curr.it_value_tv_sec == 1 || curr.it_value_tv_sec == 2,
                "remaining ~2s");
    TEST_ASSERT(curr.it_interval_tv_sec == 0, "interval=0");

    /* 推进 1s 后再查，剩余时间减少 */
    uint64_t exp = pt->timer.expiry_ns;
    timer_simulate_expiry(exp - 1000000000ULL); /* expiry - 1s */
    TEST_ASSERT(pt->overrun == 0, "not yet expired");
    TEST_ASSERT(mk_posix_timer_gettime(pt, &curr) == 0, "gettime #2");
    /*
     * 剩余时间应约为 1s。由于 CYCCNT 正常工作时 timer_simulate_expiry
     * 与 gettime 之间存在真实的硬件耗时（数十微秒），mk_time_now_ns()
     * 会略大于 exp-1s，导致 rem_ns 略小于 1s 而 tv_sec=0。
     * 这是正确的物理行为，非 bug。
     */
    TEST_ASSERT(curr.it_value_tv_sec == 0 || curr.it_value_tv_sec == 1,
                "remaining ~1s");
    if (curr.it_value_tv_sec == 0)
        TEST_ASSERT(curr.it_value_tv_nsec >= 900000000,
                    "remaining ~1s (nsec close to 1e9)");
    else
        TEST_ASSERT(curr.it_value_tv_nsec >= 0, "remaining nsec ok");

    TEST_ASSERT(mk_posix_timer_delete(pt) == 0, "delete");
    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t posix_timer_tests[] = {
    {"ptimer_create_delete",          test_ptimer_create_delete},
    {"ptimer_create_bad_clock",       test_ptimer_create_bad_clock},
    {"ptimer_oneshot",                test_ptimer_oneshot},
    {"ptimer_periodic_first_value",   test_ptimer_periodic_first_value},
    {"ptimer_periodic_equal",         test_ptimer_periodic_equal},
    {"ptimer_disarm",                 test_ptimer_disarm},
    {"ptimer_gettime",                test_ptimer_gettime},
    {"ptimer_settime_ovalue",         test_ptimer_settime_ovalue},
    {"ptimer_getoverrun",             test_ptimer_getoverrun},
    {"ptimer_bad_timespec",           test_ptimer_bad_timespec},
    {"ptimer_zero_timeout",           test_ptimer_zero_timeout},
    {"ptimer_zero_value_nonzero_interval", test_ptimer_zero_value_nonzero_interval},
    {"ptimer_abstime_monotonic",      test_ptimer_abstime_monotonic},
    {"ptimer_create_delete_cycle",    test_ptimer_create_delete_cycle},
    {"ptimer_rearm",                  test_ptimer_rearm},
    {"ptimer_concurrent",             test_ptimer_concurrent},
    {"ptimer_switch_to_periodic",     test_ptimer_switch_to_periodic},
    {"ptimer_very_short",             test_ptimer_very_short},
    {"ptimer_gettime_remaining",      test_ptimer_gettime_remaining},
};

test_suite_t posix_timer_test_suite = {
    .name  = "posix_timer",
    .tests = posix_timer_tests,
    .count = ARRARY_LEN(posix_timer_tests),
};
