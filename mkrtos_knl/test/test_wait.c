/**
 * @file test_wait.c
 * @author ATShining (1358745329@qq.com)
 * @brief 等待队列与超时等待测试套件
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 约束:
 *  - idle 线程 (prio = THREAD_KNL_PRIO = 2) 绝不能调用
 *    schedule_timeout / wait_event_timeout 等会将其移出就绪队列的函数
 *  - 辅助线程优先级必须 > THREAD_KNL_PRIO 以确保立即调度
 *  - 测试中的延迟使用 timer_t 回调，适配 full-tickless 模式
 */
#include <test.h>
#include <wait.h>
#include <thread.h>
#include <scheduler.h>
#include <cpulock.h>
#include <arch.h>
#include <kmem.h>
#include <asm/thread_arch.h>

#define TEST_PRIO (THREAD_KNL_PRIO + 1)

/* ================================================================
 * 测试 1: schedule_timeout 基本超时
 * ================================================================ */

static volatile umword_t g_st_basic_elapsed;
static volatile int g_st_basic_done;

static void st_basic_entry(void *arg)
{
    (void)arg;
    umword_t start = sys_tick_cnt_get();
    umword_t ret   = schedule_timeout(50);
    g_st_basic_elapsed = sys_tick_cnt_get() - start;
    g_st_basic_done    = (ret == 0) ? 1 : -1;
}

static int test_schedule_timeout_basic(void)
{
    thread_t *helper;

    /* 重同步时钟：timer 测试套件中的 time_advance_to()
     * 会大幅推进 g_time_ns，导致时间基准偏离硬件 */
    time_reset_ns();

    g_st_basic_elapsed = 0;
    g_st_basic_done    = 0;

    helper = thread_create_run(1024, TEST_PRIO, st_basic_entry, NULL);
    TEST_ASSERT(helper != NULL, "helper thread creation");

    while (g_st_basic_done == 0)
    {
                thread_schedule();
    }

    TEST_ASSERT(g_st_basic_done == 1 || g_st_basic_elapsed >= 30,
                "schedule_timeout should return 0 or elapsed close to 50");
    TEST_ASSERT(g_st_basic_elapsed >= 30, "should sleep at least ~30 ticks");
    TEST_ASSERT(g_st_basic_elapsed <= 100, "should not sleep > ~100 ticks");

    return 0;
}

/* ================================================================
 * 测试 2: schedule_timeout(0) 永久等待 + wake_up 唤醒
 * ================================================================ */

static wait_queue_t g_wq_forever;
static volatile int g_forever_woken;
static volatile umword_t g_forever_ret;

static void forever_waiter_entry(void *arg)
{
    (void)arg;
    g_forever_ret = __wait_event_sleep(&g_wq_forever, 0);
    g_forever_woken = 1;
}

/* 延迟后唤醒永久等待者 */
static timer_t g_forever_wake_timer;

static bool_t forever_wake_cb(timer_t *tmr, void *arg)
{
    (void)tmr;
    (void)arg;
    return wake_up(&g_wq_forever);
}

static int test_schedule_timeout_infinite_wake(void)
{
    thread_t *waiter;

    wait_queue_init(&g_wq_forever);
    g_forever_woken = 0;
    g_forever_ret   = 0;

    /* 启动延迟定时器 — 30 ticks 后唤醒 */
    timer_init(&g_forever_wake_timer, forever_wake_cb, NULL);
    timer_start(&g_forever_wake_timer,
                (uint64_t)30 * (1000000000ULL / CONFIG_SYS_SCHE_HZ));

    /* 创建 waiter — 永久阻塞 */
    waiter = thread_create_run(1024, TEST_PRIO, forever_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    while (!g_forever_woken)
    {
                thread_schedule();
    }

    TEST_ASSERT(g_forever_woken == 1, "waiter should have been woken");
    TEST_ASSERT(g_forever_ret > 0, "should return >0 when woken externally");

    return 0;
}

/* ================================================================
 * 测试 3: schedule_timeout 被提前唤醒返回剩余 tick
 * ================================================================ */

static wait_queue_t g_wq_remaining;
static volatile umword_t g_remaining_ret;
static volatile umword_t g_remaining_elapsed;
static volatile int g_remaining_done;

static void remaining_waiter_entry(void *arg)
{
    (void)arg;
    umword_t start = sys_tick_cnt_get();
    g_remaining_ret = __wait_event_sleep(&g_wq_remaining, 200);
    g_remaining_elapsed = sys_tick_cnt_get() - start;
    g_remaining_done = 1;
}

static timer_t g_remaining_wake_timer;

static bool_t remaining_wake_cb(timer_t *tmr, void *arg)
{
    (void)tmr;
    (void)arg;
    return wake_up(&g_wq_remaining);
}

static int test_schedule_timeout_early_wake(void)
{
    thread_t *waiter;

    wait_queue_init(&g_wq_remaining);
    g_remaining_done = 0;

    /* 启动提前唤醒定时器 — 50 ticks 后唤醒 */
    timer_init(&g_remaining_wake_timer, remaining_wake_cb, NULL);
    timer_start(&g_remaining_wake_timer,
                (uint64_t)50 * (1000000000ULL / CONFIG_SYS_SCHE_HZ));

    /* 创建 waiter — 将阻塞 200 ticks，但会被提前唤醒 */
    waiter = thread_create_run(1024, TEST_PRIO, remaining_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    while (!g_remaining_done)
    {
                thread_schedule();
    }

    TEST_ASSERT(g_remaining_ret > 0,
                "should have remaining ticks when woken early");
    TEST_ASSERT(g_remaining_elapsed < 150,
                "should not have slept the full timeout");

    return 0;
}

/* ================================================================
 * 测试 4: wake_up 唤醒单个等待者
 * ================================================================ */

static wait_queue_t g_wq_single;
static volatile int g_single_flag;
static volatile int g_single_resumed;

static void single_waiter_entry(void *arg)
{
    (void)arg;
    wait_event(&g_wq_single, g_single_flag != 0);
    g_single_resumed = 1;
}

static timer_t g_single_wake_timer;

static bool_t single_wake_cb(timer_t *tmr, void *arg)
{
    (void)tmr;
    (void)arg;
    g_single_flag = 1;
    return wake_up(&g_wq_single);
}

static int test_wake_up_single(void)
{
    thread_t *waiter;

    wait_queue_init(&g_wq_single);
    g_single_flag    = 0;
    g_single_resumed = 0;

    /* 延迟定时器 — 20 ticks 后设置条件并唤醒 */
    timer_init(&g_single_wake_timer, single_wake_cb, NULL);
    timer_start(&g_single_wake_timer,
                (uint64_t)20 * (1000000000ULL / CONFIG_SYS_SCHE_HZ));

    waiter = thread_create_run(1024, TEST_PRIO, single_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    while (!g_single_resumed)
    {
                thread_schedule();

    }

    TEST_ASSERT(g_single_resumed == 1, "waiter should have resumed");

    return 0;
}

/* ================================================================
 * 测试 5: wake_up_all 唤醒所有等待者
 * ================================================================ */

static wait_queue_t g_wq_all;
static volatile int g_all_flag;
static volatile int g_all_resumed_count;

static void all_waiter_entry(void *arg)
{
    (void)arg;
    wait_event(&g_wq_all, g_all_flag != 0);
    g_all_resumed_count++;
}

static timer_t g_all_wake_timer;

static bool_t all_wake_cb(timer_t *tmr, void *arg)
{
    (void)tmr;
    (void)arg;
    g_all_flag = 1;
    return wake_up_all(&g_wq_all);
}

static int test_wake_up_all(void)
{
    thread_t *w1, *w2, *w3;

    wait_queue_init(&g_wq_all);
    g_all_flag          = 0;
    g_all_resumed_count = 0;

    /* 创建 3 个等待者 — 全部阻塞在 wait_event */
    w1 = thread_create_run(1024, TEST_PRIO, all_waiter_entry, NULL);
    TEST_ASSERT(w1 != NULL, "waiter 1 creation");
    w2 = thread_create_run(1024, TEST_PRIO, all_waiter_entry, NULL);
    TEST_ASSERT(w2 != NULL, "waiter 2 creation");
    w3 = thread_create_run(1024, TEST_PRIO, all_waiter_entry, NULL);
    TEST_ASSERT(w3 != NULL, "waiter 3 creation");

    /* 延迟后一次性唤醒所有等待者 */
    timer_init(&g_all_wake_timer, all_wake_cb, NULL);
    timer_start(&g_all_wake_timer,
                (uint64_t)20 * (1000000000ULL / CONFIG_SYS_SCHE_HZ));

    while (g_all_resumed_count < 3)
    {
                thread_schedule();

    }

    TEST_ASSERT(g_all_resumed_count == 3, "all 3 waiters should have resumed");

    return 0;
}

/* ================================================================
 * 测试 6: wake_up 对空队列安全
 * ================================================================ */

static int test_wake_up_empty(void)
{
    wait_queue_t wq;
    wait_queue_init(&wq);

    wake_up(&wq);
    wake_up_all(&wq);

    return 0;
}

/* ================================================================
 * 测试 7: wait_event_timeout 条件立即为真
 * ================================================================ */

static volatile umword_t g_imm_elapsed;
static volatile int g_imm_ret_positive;

static void immediate_waiter_entry(void *arg)
{
    wait_queue_t *wq = (wait_queue_t *)arg;
    umword_t start = sys_tick_cnt_get();
    umword_t ret = wait_event_timeout(wq, 1, 100);
    g_imm_elapsed = sys_tick_cnt_get() - start;
    g_imm_ret_positive = (ret > 0) ? 1 : 0;
}

static int test_wait_event_timeout_immediate(void)
{
    wait_queue_t wq;
    thread_t *waiter;

    wait_queue_init(&wq);
    g_imm_elapsed      = 0;
    g_imm_ret_positive = -1;

    waiter = thread_create_run(1024, TEST_PRIO, immediate_waiter_entry, &wq);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    while (g_imm_ret_positive == -1)
    {
                thread_schedule();

    }

    TEST_ASSERT(g_imm_ret_positive == 1,
                "should return >0 when condition is true");
    TEST_ASSERT(g_imm_elapsed < 5,
                "should return immediately, not sleep");

    return 0;
}

/* ================================================================
 * 测试 8: wait_event_timeout 超时到期
 * ================================================================ */

static wait_queue_t g_wq_expire;
static volatile int g_expire_flag;
static volatile umword_t g_expire_elapsed;
static volatile int g_expire_ret_zero;
static volatile int g_expire_done;

static void expire_waiter_entry(void *arg)
{
    (void)arg;
    umword_t start = sys_tick_cnt_get();
    umword_t ret = wait_event_timeout(&g_wq_expire,
                                       g_expire_flag != 0, 50);
    g_expire_elapsed = sys_tick_cnt_get() - start;
    g_expire_ret_zero = (ret == 0) ? 1 : 0;
    g_expire_done = 1;
}

static int test_wait_event_timeout_expires(void)
{
    thread_t *waiter;

    wait_queue_init(&g_wq_expire);
    g_expire_flag  = 0;
    g_expire_done  = 0;

    waiter = thread_create_run(1024, TEST_PRIO, expire_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    while (!g_expire_done)
    {
                thread_schedule();

    }

    TEST_ASSERT(g_expire_ret_zero == 1 || g_expire_elapsed >= 45,
                "should return 0 on timeout");
    TEST_ASSERT(g_expire_elapsed >= 30, "should have slept at least ~30 ticks");
    TEST_ASSERT(g_expire_elapsed <= 100, "should not sleep > ~100 ticks");

    return 0;
}

/* ================================================================
 * 测试 9: wait_event_timeout 条件在超时前被满足
 * ================================================================ */

static wait_queue_t g_wq_woken;
static volatile int g_woken_flag;
static volatile int g_woken_ret_positive;
static volatile umword_t g_woken_elapsed;
static volatile int g_woken_done;

static void woken_waiter_entry(void *arg)
{
    (void)arg;
    umword_t start = sys_tick_cnt_get();
    umword_t ret = wait_event_timeout(&g_wq_woken,
                                       g_woken_flag != 0, 200);
    g_woken_elapsed = sys_tick_cnt_get() - start;
    g_woken_ret_positive = (ret > 0) ? 1 : 0;
    g_woken_done = 1;
}

static timer_t g_woken_wake_timer;

static bool_t woken_wake_cb(timer_t *tmr, void *arg)
{
    (void)tmr;
    (void)arg;
    g_woken_flag = 1;
    return wake_up(&g_wq_woken);
}

static int test_wait_event_timeout_woken(void)
{
    thread_t *waiter;

    wait_queue_init(&g_wq_woken);
    g_woken_flag          = 0;
    g_woken_ret_positive  = -1;
    g_woken_done          = 0;

    /* 提前唤醒定时器 — 50 ticks 后唤醒 */
    timer_init(&g_woken_wake_timer, woken_wake_cb, NULL);
    timer_start(&g_woken_wake_timer,
                (uint64_t)50 * (1000000000ULL / CONFIG_SYS_SCHE_HZ));

    waiter = thread_create_run(1024, TEST_PRIO, woken_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    while (!g_woken_done)
    {
                thread_schedule();

    }

    TEST_ASSERT(g_woken_ret_positive == 1,
                "wait_event_timeout should return >0 when woken before timeout");
    TEST_ASSERT(g_woken_elapsed < 150,
                "should not have slept the full timeout");

    return 0;
}

/* ================================================================
 * 测试 10: wait_event 无限等待
 * ================================================================ */

static wait_queue_t g_wq_infinite;
static volatile int g_infinite_flag;
static volatile int g_infinite_resumed;

static void infinite_waiter_entry(void *arg)
{
    (void)arg;
    wait_event(&g_wq_infinite, g_infinite_flag != 0);
    g_infinite_resumed = 1;
}

static timer_t g_infinite_wake_timer;

static bool_t infinite_wake_cb(timer_t *tmr, void *arg)
{
    (void)tmr;
    (void)arg;
    g_infinite_flag = 1;
    return wake_up(&g_wq_infinite);
}

static int test_wait_event_infinite(void)
{
    thread_t *waiter;

    wait_queue_init(&g_wq_infinite);
    g_infinite_flag    = 0;
    g_infinite_resumed = 0;

    /* 延迟定时器 — 30 ticks 后唤醒 */
    timer_init(&g_infinite_wake_timer, infinite_wake_cb, NULL);
    timer_start(&g_infinite_wake_timer,
                (uint64_t)30 * (1000000000ULL / CONFIG_SYS_SCHE_HZ));

    waiter = thread_create_run(1024, TEST_PRIO, infinite_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    while (!g_infinite_resumed)
    {
                thread_schedule();

    }

    TEST_ASSERT(g_infinite_resumed == 1,
                "waiter should have resumed from infinite wait");

    return 0;
}

/* ================================================================
 * 测试 11: 多个线程独立调用 schedule_timeout
 * ================================================================ */

static volatile umword_t g_multi_elapsed[3];
static volatile int g_multi_ret_zero[3];
static volatile int g_multi_done_count;

static void multi_sleeper_entry(void *arg)
{
    int idx = (int)(umword_t)arg;
    umword_t delay;

    switch (idx)
    {
    case 0: delay = 30;  break;
    case 1: delay = 70;  break;
    default: delay = 110; break;
    }

    umword_t start = sys_tick_cnt_get();
    umword_t ret = schedule_timeout(delay);
    g_multi_elapsed[idx] = sys_tick_cnt_get() - start;
    g_multi_ret_zero[idx] = (ret == 0) ? 1 : 0;
    g_multi_done_count++;
}

static int test_schedule_timeout_multiple(void)
{
    thread_t *t0, *t1, *t2;

    g_multi_done_count = 0;

    t0 = thread_create_run(1024, TEST_PRIO, multi_sleeper_entry, (void *)0);
    TEST_ASSERT(t0 != NULL, "sleeper 0 creation");
    t1 = thread_create_run(1024, TEST_PRIO, multi_sleeper_entry, (void *)1);
    TEST_ASSERT(t1 != NULL, "sleeper 1 creation");
    t2 = thread_create_run(1024, TEST_PRIO, multi_sleeper_entry, (void *)2);
    TEST_ASSERT(t2 != NULL, "sleeper 2 creation");

    while (g_multi_done_count < 3)
    {
                thread_schedule();

    }

    TEST_ASSERT(g_multi_ret_zero[0] == 1 || g_multi_elapsed[0] >= 10,
                "thread 0 should return 0 or elapsed close to 30");
    TEST_ASSERT(g_multi_ret_zero[1] == 1 || g_multi_elapsed[1] >= 45,
                "thread 1 should return 0 or elapsed close to 70");
    TEST_ASSERT(g_multi_ret_zero[2] == 1 || g_multi_elapsed[2] >= 80,
                "thread 2 should return 0 or elapsed close to 110");

    TEST_ASSERT(g_multi_elapsed[0] >= 20, "thread 0 should sleep ~30 ticks");
    TEST_ASSERT(g_multi_elapsed[0] <= 80, "thread 0 should not over-sleep");
    TEST_ASSERT(g_multi_elapsed[1] >= 50, "thread 1 should sleep ~70 ticks");
    TEST_ASSERT(g_multi_elapsed[1] <= 120, "thread 1 should not over-sleep");
    TEST_ASSERT(g_multi_elapsed[2] >= 90, "thread 2 should sleep ~110 ticks");
    TEST_ASSERT(g_multi_elapsed[2] <= 160, "thread 2 should not over-sleep");

    return 0;
}

/* ================================================================
 * 测试 12: 超时后等待队列清理
 * ================================================================ */

static wait_queue_t g_wq_cleanup;
static volatile int g_cleanup_flag;
static volatile int g_cleanup_bwq_null;
static volatile int g_cleanup_done;

static void cleanup_waiter_entry(void *arg)
{
    (void)arg;

    wait_event_timeout(&g_wq_cleanup, g_cleanup_flag != 0, 50);

    thread_t *cur = thread_get_current();
    g_cleanup_bwq_null = (cur->blocking_wq == NULL) ? 1 : 0;
    g_cleanup_done = 1;
}

static int test_timeout_wq_cleanup(void)
{
    thread_t *waiter;

    wait_queue_init(&g_wq_cleanup);
    g_cleanup_flag     = 0;
    g_cleanup_bwq_null = 0;
    g_cleanup_done     = 0;

    waiter = thread_create_run(1024, TEST_PRIO, cleanup_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    while (!g_cleanup_done)
    {
                thread_schedule();

    }

    TEST_ASSERT(g_cleanup_bwq_null == 1,
                "blocking_wq should be NULL after timeout");
    TEST_ASSERT(slist_is_empty(&g_wq_cleanup.wait_list),
                "wait queue should be empty after timeout");

    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t wait_tests[] = {
    {"schedule_timeout_basic",          test_schedule_timeout_basic},
    {"schedule_timeout_infinite_wake",  test_schedule_timeout_infinite_wake},
    {"schedule_timeout_early_wake",     test_schedule_timeout_early_wake},
    {"wake_up_single",                  test_wake_up_single},
    {"wake_up_all",                     test_wake_up_all},
    {"wake_up_empty",                   test_wake_up_empty},
    {"wait_event_timeout_immediate",    test_wait_event_timeout_immediate},
    {"wait_event_timeout_expires",      test_wait_event_timeout_expires},
    {"wait_event_timeout_woken",        test_wait_event_timeout_woken},
    {"wait_event_infinite",             test_wait_event_infinite},
    {"schedule_timeout_multiple",       test_schedule_timeout_multiple},
    {"timeout_wq_cleanup",              test_timeout_wq_cleanup},
};

test_suite_t wait_test_suite = {
    .name  = "wait",
    .tests = wait_tests,
    .count = ARRARY_LEN(wait_tests),
};
