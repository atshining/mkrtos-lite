/**
 * @file test_poll.c
 * @author ATShining (1358745329@qq.com)
 * @brief poll 框架测试 — mk_chardev_poll / mk_chardev_poll_notify
 * @version 0.2
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2026
 *
 * 测试覆盖:
 *  - poll 回调调用、事件过滤、无回调默认行为
 *  - NULL/dev 参数校验
 *  - poll_notify 单/多线程唤醒
 *  - 超时唤醒路径
 *  - 重复 poll-notify 周期（验证清理正确）
 *  - 并发多设备等待
 */

#include <test.h>
#include <chardev.h>
#include <poll.h>
#include <wait.h>
#include <err.h>
#include <time.h>
#include <thread.h>
#include <cpulock.h>
#include <string.h>
#include <scheduler.h>
#include <asm/thread_arch.h>
#include <kmem.h>

#define TEST_PRIO (MK_THREAD_KNL_PRIO + 1)

/* ================================================================
 * Mock 设备 — 可控制 poll 返回值
 * ================================================================ */

static int g_mock_poll_events;  /* mock poll 返回的就绪事件 */

static int mock_poll_cb(void *priv, int events)
{
    (void)priv;
    return events & g_mock_poll_events;
}

static int mock_open_cb(void *priv, int flags)
{
    (void)priv;
    (void)flags;
    return 0;
}

static int mock_close_cb(void *priv)
{
    (void)priv;
    return 0;
}

static int mock_write_cb(void *priv, const uint8_t *buf, size_t len, int flags)
{
    (void)priv; (void)buf; (void)len; (void)flags;
    return (int)len;
}

static int mock_read_cb(void *priv, uint8_t *buf, size_t len, int flags)
{
    (void)priv; (void)buf; (void)len; (void)flags;
    return 0;
}

static int mock_ioctl_cb(void *priv, int cmd, void *arg)
{
    (void)priv; (void)cmd; (void)arg;
    return 0;
}

static const mk_chardev_ops_t mock_poll_ops = {
    .open  = mock_open_cb,
    .close = mock_close_cb,
    .write = mock_write_cb,
    .read  = mock_read_cb,
    .ioctl = mock_ioctl_cb,
    .poll  = mock_poll_cb,
};

static mk_chardev_t mock_poll_dev = {
    .name = "mock_poll",
    .priv = NULL,
    .ops  = &mock_poll_ops,
};

/* 无 poll 回调的 mock 设备 */
static const mk_chardev_ops_t mock_nopoll_ops = {
    .open  = mock_open_cb,
    .close = mock_close_cb,
    .write = mock_write_cb,
    .read  = mock_read_cb,
    .ioctl = mock_ioctl_cb,
    .poll  = NULL,
};

static mk_chardev_t mock_nopoll_dev = {
    .name = "mock_nopoll",
    .priv = NULL,
    .ops  = &mock_nopoll_ops,
};

/* 第二个 mock 设备（用于多设备并发测试） */
static int g_mock2_poll_events;

static int mock2_poll_cb(void *priv, int events)
{
    (void)priv;
    return events & g_mock2_poll_events;
}

static const mk_chardev_ops_t mock2_poll_ops = {
    .open  = mock_open_cb,
    .close = mock_close_cb,
    .write = mock_write_cb,
    .read  = mock_read_cb,
    .ioctl = mock_ioctl_cb,
    .poll  = mock2_poll_cb,
};

static mk_chardev_t mock2_poll_dev = {
    .name = "mock_poll2",
    .priv = NULL,
    .ops  = &mock2_poll_ops,
};

/* ================================================================
 * 测试 1: mk_chardev_poll — 有 poll 回调，各种事件组合
 * ================================================================ */

static int test_chardev_poll_with_callback(void)
{
    int revents;
    int ret = mk_chardev_register(&mock_poll_dev);
    TEST_ASSERT(ret == 0, "mk_chardev_register mock_poll");

    /* 双向就绪 */
    g_mock_poll_events = POLLIN | POLLOUT;
    revents = mk_chardev_poll(&mock_poll_dev, POLLIN | POLLOUT);
    TEST_ASSERT((revents & POLLIN) != 0, "POLLIN should be set");
    TEST_ASSERT((revents & POLLOUT) != 0, "POLLOUT should be set");

    /* 仅 POLLOUT 就绪，但请求了 POLLIN */
    g_mock_poll_events = POLLOUT;
    revents = mk_chardev_poll(&mock_poll_dev, POLLIN | POLLOUT);
    TEST_ASSERT((revents & POLLIN) == 0, "POLLIN should NOT be set");
    TEST_ASSERT((revents & POLLOUT) != 0, "POLLOUT should be set");

    /* 无事件就绪 */
    g_mock_poll_events = 0;
    revents = mk_chardev_poll(&mock_poll_dev, POLLIN | POLLOUT);
    TEST_ASSERT(revents == 0, "revents should be 0 when nothing ready");

    /* 请求了 POLLIN 但设备仅 POLLOUT 就绪 */
    g_mock_poll_events = POLLOUT;
    revents = mk_chardev_poll(&mock_poll_dev, POLLIN);
    TEST_ASSERT(revents == 0, "revents should be 0 when only POLLIN requested but POLLOUT ready");

    /* 请求了 POLLOUT 但设备仅 POLLIN 就绪 */
    g_mock_poll_events = POLLIN;
    revents = mk_chardev_poll(&mock_poll_dev, POLLOUT);
    TEST_ASSERT(revents == 0, "revents should be 0 when only POLLOUT requested but POLLIN ready");

    return 0;
}

/* ================================================================
 * 测试 2: mk_chardev_poll — 无 poll 回调默认行为
 * ================================================================ */

static int test_chardev_poll_no_callback(void)
{
    int revents;
    int ret = mk_chardev_register(&mock_nopoll_dev);
    TEST_ASSERT(ret == 0, "mk_chardev_register mock_nopoll");

    revents = mk_chardev_poll(&mock_nopoll_dev, POLLIN | POLLOUT);
    TEST_ASSERT((revents & POLLIN) != 0, "default: POLLIN should be set");
    TEST_ASSERT((revents & POLLOUT) != 0, "default: POLLOUT should be set");

    revents = mk_chardev_poll(&mock_nopoll_dev, POLLIN);
    TEST_ASSERT((revents & POLLIN) != 0, "default: POLLIN only");
    TEST_ASSERT((revents & POLLOUT) == 0, "default: no POLLOUT when not requested");

    revents = mk_chardev_poll(&mock_nopoll_dev, POLLOUT);
    TEST_ASSERT((revents & POLLOUT) != 0, "default: POLLOUT only");

    /* 请求了未支持的事件 → 不应返回 POLLERR（未知事件按未就绪处理） */
    revents = mk_chardev_poll(&mock_nopoll_dev, POLLPRI);
    TEST_ASSERT(revents == 0, "default: POLLPRI should not be set");

    return 0;
}

/* ================================================================
 * 测试 3: mk_chardev_poll — NULL/dev 参数校验
 * ================================================================ */

static int test_chardev_poll_null(void)
{
    int revents;

    revents = mk_chardev_poll(NULL, POLLIN);
    TEST_ASSERT((revents & POLLERR) != 0, "mk_chardev_poll(NULL) → POLLERR");

    mk_chardev_t bad_dev = { .name = "bad", .priv = NULL, .ops = NULL };
    revents = mk_chardev_poll(&bad_dev, POLLIN);
    TEST_ASSERT((revents & POLLERR) != 0, "mk_chardev_poll(NULL ops) → POLLERR");

    return 0;
}

/* ================================================================
 * 测试 4: mk_chardev_poll_notify — 单线程唤醒
 * ================================================================ */

static volatile int g_wakeup_1_woken;
static volatile int64_t g_wakeup_1_ret;

static void waiter_1_entry(void *arg)
{
    mk_chardev_t *dev = (mk_chardev_t *)arg;
    mk_poll_waiter_t waiter;
    mword_t s;

    s = mk_cpulock_lock();
    mk_slist_init(&waiter.node);
    waiter.thread = mk_thread_get_current();
    mk_slist_add_append(&dev->poll_waiters, &waiter.node);
    g_wakeup_1_ret = mk_schedule_timeout_ns(MK_WAIT_FOREVER_NS);
    mk_slist_del(&waiter.node);
    mk_cpulock_set(s);
    g_wakeup_1_woken = 1;
}

static int test_chardev_poll_notify_single(void)
{
    mk_thread_t *helper;

    g_wakeup_1_woken = 0;
    g_wakeup_1_ret = 1;

    helper = mk_thread_create_run(1024, TEST_PRIO, waiter_1_entry, &mock_poll_dev);
    TEST_ASSERT(helper != NULL, "helper creation");

    /* 等待 helper 进入 SUSPEND */
    int spin = 0;
    while (!g_wakeup_1_woken &&
           !(mk_thread_get_status(helper) & MK_THREAD_SUSPEND)) {
        spin++;
        TEST_ASSERT(spin < 100000, "helper should enter SUSPEND");
    }

    mk_chardev_poll_notify(&mock_poll_dev);

    spin = 0;
    while (!g_wakeup_1_woken) {
        mk_thread_schedule();
        spin++;
        TEST_ASSERT(spin < 10000, "helper should be woken");
    }

    TEST_ASSERT(g_wakeup_1_ret == -EINTR,
                "mk_schedule_timeout_ns should return -EINTR after notify");

    return 0;
}

/* ================================================================
 * 测试 5: mk_chardev_poll_notify — 多等待者并发唤醒（同一设备）
 *
 * 3 个线程同时 poll 同一设备，一次 notify 全部唤醒。
 * ================================================================ */

#define MULTI_WAITERS 3
static volatile int g_multi_woken[MULTI_WAITERS];
static volatile int64_t g_multi_ret[MULTI_WAITERS];

static void multi_waiter_entry(void *arg)
{
    mk_chardev_t *dev = (mk_chardev_t *)arg;
    mk_poll_waiter_t waiter;
    mk_thread_t *cur = mk_thread_get_current();
    int idx = cur->tid % MULTI_WAITERS; /* 简单的 idx 映射 */
    mword_t s;

    s = mk_cpulock_lock();
    mk_slist_init(&waiter.node);
    waiter.thread = cur;
    mk_slist_add_append(&dev->poll_waiters, &waiter.node);
    g_multi_ret[idx] = mk_schedule_timeout_ns(MK_WAIT_FOREVER_NS);
    mk_slist_del(&waiter.node);
    mk_cpulock_set(s);
    g_multi_woken[idx] = 1;
}

static int test_chardev_poll_notify_multi(void)
{
    mk_thread_t *helpers[MULTI_WAITERS];
    int i;

    for (i = 0; i < MULTI_WAITERS; i++) {
        g_multi_woken[i] = 0;
        g_multi_ret[i] = 1;
    }

    /* 注册独立的 mock2 设备，避免与前面测试的残留 waiter 冲突 */
    int ret = mk_chardev_register(&mock2_poll_dev);
    TEST_ASSERT(ret == 0, "mk_chardev_register mock2");

    for (i = 0; i < MULTI_WAITERS; i++) {
        helpers[i] = mk_thread_create_run(1024, TEST_PRIO + i,
                                       multi_waiter_entry, &mock2_poll_dev);
        TEST_ASSERT(helpers[i] != NULL, "multi helper creation");
    }

    /* 等待所有 helper 进入 SUSPEND */
    {
        int spin = 0;
        int all_suspended = 0;
        while (!all_suspended && spin < 100000) {
            all_suspended = 1;
            for (i = 0; i < MULTI_WAITERS; i++) {
                if (!(mk_thread_get_status(helpers[i]) & MK_THREAD_SUSPEND))
                    all_suspended = 0;
            }
            spin++;
        }
        TEST_ASSERT(spin < 100000, "all helpers should enter SUSPEND");
    }

    /* 一次 notify 唤醒全部 */
    mk_chardev_poll_notify(&mock2_poll_dev);

    /* 等待所有 helper 被唤醒 */
    {
        int spin = 0;
        int all_woken = 0;
        while (!all_woken && spin < 10000) {
            mk_thread_schedule();
            all_woken = 1;
            for (i = 0; i < MULTI_WAITERS; i++) {
                if (!g_multi_woken[i]) all_woken = 0;
            }
            spin++;
        }
        TEST_ASSERT(spin < 10000, "all helpers should be woken");
    }

    /* 验证全部通过 signal 唤醒 */
    for (i = 0; i < MULTI_WAITERS; i++) {
        TEST_ASSERT(g_multi_woken[i] == 1, "each helper should be woken");
        TEST_ASSERT(g_multi_ret[i] == -EINTR,
                    "each helper should return -EINTR");
    }

    return 0;
}

/* ================================================================
 * 测试 6: mk_chardev_poll_notify — 有限超时唤醒
 *
 * 线程用 500ms 超时等待，不调用 notify，验证超时路径。
 * ================================================================ */

static volatile int g_timeout_woken;
static volatile int64_t g_timeout_ret;

static void timeout_waiter_entry(void *arg)
{
    mk_chardev_t *dev = (mk_chardev_t *)arg;
    mk_poll_waiter_t waiter;
    mword_t s;

    s = mk_cpulock_lock();
    mk_slist_init(&waiter.node);
    waiter.thread = mk_thread_get_current();
    mk_slist_add_append(&dev->poll_waiters, &waiter.node);

    /* 100ms 超时 — 不应被 notify，应自然超时 */
    g_timeout_ret = mk_schedule_timeout_ns(MK_MS_TO_NS(100));

    mk_slist_del(&waiter.node);
    mk_cpulock_set(s);
    g_timeout_woken = 1;
}

static int test_chardev_poll_timeout(void)
{
    mk_thread_t *helper;

    g_timeout_woken = 0;
    g_timeout_ret = 1;

    helper = mk_thread_create_run(1024, TEST_PRIO, timeout_waiter_entry,
                               &mock_poll_dev);
    TEST_ASSERT(helper != NULL, "timeout helper creation");

    /* 等待 helper 完成（超时后自然唤醒） */
    int spin = 0;
    while (!g_timeout_woken) {
        mk_thread_schedule();
        spin++;
        TEST_ASSERT(spin < 20000, "helper should wake on timeout");
    }

    /*
     * 100ms 超时 → mk_schedule_timeout_ns 应返回 0。
     * 注意：wait.c 中对于完全超时（elapsed >= timeout）
     * 返回 0，不是剩余 ns。
     */
    TEST_ASSERT(g_timeout_ret == 0,
                "timeout should return 0 (fully elapsed)");

    return 0;
}

/* ================================================================
 * 测试 7: mk_chardev_poll_notify — 重复 poll-notify 周期
 *
 * 同一线程执行两次 poll → notify → poll → notify，
 * 验证每次的 waiter 清理正确，不残留。
 * ================================================================ */

static volatile int g_cycle_phase;  /* 0/1 指示当前阶段 */
static volatile int g_cycle_ret[2];
static volatile int g_cycle_done;   /* helper 已完成 */
static mk_chardev_t *g_cycle_dev;

static void cycle_waiter_entry(void *arg)
{
    (void)arg;
    mk_poll_waiter_t waiter;
    mk_thread_t *cur = mk_thread_get_current();
    mword_t s;
    int phase;

    for (phase = 0; phase < 2; phase++) {
        s = mk_cpulock_lock();
        mk_slist_init(&waiter.node);
        waiter.thread = cur;
        mk_slist_add_append(&g_cycle_dev->poll_waiters, &waiter.node);

        g_cycle_phase = phase; /* 告知主线程：我已注册，可以 notify */
        g_cycle_ret[phase] = mk_schedule_timeout_ns(MK_WAIT_FOREVER_NS);

        mk_slist_del(&waiter.node);
        mk_cpulock_set(s);
    }

    g_cycle_done = 1;
}

static int test_chardev_poll_notify_cycle(void)
{
    mk_thread_t *helper;

    g_cycle_dev = &mock_poll_dev;
    g_cycle_phase = -1;
    g_cycle_ret[0] = 1;
    g_cycle_ret[1] = 1;
    g_cycle_done = 0;

    helper = mk_thread_create_run(1024, TEST_PRIO, cycle_waiter_entry, NULL);
    TEST_ASSERT(helper != NULL, "cycle helper creation");

    /* 第一轮 */
    {
        int spin = 0;
        while (g_cycle_phase != 0 && spin < 100000) spin++;
        TEST_ASSERT(spin < 100000, "phase 0: helper should register");
    }
    mk_chardev_poll_notify(g_cycle_dev);

    /* 等待第一轮完成 */
    {
        int spin = 0;
        while (g_cycle_phase != 1 && spin < 10000) {
            mk_thread_schedule();
            spin++;
        }
        TEST_ASSERT(spin < 10000, "phase 1: helper should re-register");
    }
    TEST_ASSERT(g_cycle_ret[0] == -EINTR, "phase 0: should be signalled");

    /* 第二轮 */
    mk_chardev_poll_notify(g_cycle_dev);

    /* 等待 helper 完成 */
    {
        int spin = 0;
        while (!g_cycle_done && spin < 10000) {
            mk_thread_schedule();
            spin++;
        }
        TEST_ASSERT(spin < 10000, "helper should finish after phase 1");
    }

    TEST_ASSERT(g_cycle_ret[1] == -EINTR, "phase 1: should be signalled");

    return 0;
}

/* ================================================================
 * 测试 8: mk_chardev_poll_notify — NULL / 空队列安全
 * ================================================================ */

static int test_chardev_poll_notify_null(void)
{
    mk_chardev_poll_notify(NULL);
    TEST_ASSERT(1, "mk_chardev_poll_notify(NULL) should not crash");
    return 0;
}

static int test_chardev_poll_notify_empty(void)
{
    mk_chardev_poll_notify(&mock_nopoll_dev);
    TEST_ASSERT(1, "mk_chardev_poll_notify on empty queue should be no-op");
    return 0;
}

/* ================================================================
 * 测试 9: mk_chardev_poll_notify — 唤醒后队列为空
 *
 * 验证 notify 已将 waiter 移除，再次 notify 是空操作。
 * ================================================================ */

static int test_chardev_poll_notify_double(void)
{
    mk_thread_t *helper;

    g_wakeup_1_woken = 0;
    g_wakeup_1_ret = 1;

    helper = mk_thread_create_run(1024, TEST_PRIO, waiter_1_entry, &mock_poll_dev);
    TEST_ASSERT(helper != NULL, "helper creation");

    /* 等待 SUSPEND */
    int spin = 0;
    while (!g_wakeup_1_woken &&
           !(mk_thread_get_status(helper) & MK_THREAD_SUSPEND)) {
        spin++;
        TEST_ASSERT(spin < 100000, "helper should enter SUSPEND");
    }

    /* 第一次 notify — 唤醒 helper */
    mk_chardev_poll_notify(&mock_poll_dev);

    spin = 0;
    while (!g_wakeup_1_woken) {
        mk_thread_schedule();
        spin++;
        TEST_ASSERT(spin < 10000, "helper should be woken");
    }

    /* 第二次 notify — 队列应为空，安全无操作 */
    mk_chardev_poll_notify(&mock_poll_dev);
    TEST_ASSERT(1, "double notify should be safe no-op");

    return 0;
}

/* ================================================================
 * 测试 10: 多设备并发 poll — 两个设备各有等待者
 *
 * helper A poll dev1, helper B poll dev2。
 * notify dev1 → 只唤醒 A，B 继续阻塞。
 * notify dev2 → 唤醒 B。
 * ================================================================ */

static volatile int g_concurrent_woken[2];
static volatile int64_t g_concurrent_ret[2];

static void concurrent_waiter_entry(void *arg)
{
    mk_chardev_t *dev = (mk_chardev_t *)arg;
    mk_poll_waiter_t waiter;
    mk_thread_t *cur = mk_thread_get_current();
    int idx = (dev == &mock_poll_dev) ? 0 : 1;
    mword_t s;

    s = mk_cpulock_lock();
    mk_slist_init(&waiter.node);
    waiter.thread = cur;
    mk_slist_add_append(&dev->poll_waiters, &waiter.node);
    g_concurrent_ret[idx] = mk_schedule_timeout_ns(MK_WAIT_FOREVER_NS);
    mk_slist_del(&waiter.node);
    mk_cpulock_set(s);
    g_concurrent_woken[idx] = 1;
}

static int test_chardev_poll_concurrent_devices(void)
{
    mk_thread_t *h0, *h1;

    g_concurrent_woken[0] = 0;
    g_concurrent_woken[1] = 0;
    g_concurrent_ret[0] = 1;
    g_concurrent_ret[1] = 1;

    h0 = mk_thread_create_run(1024, TEST_PRIO, concurrent_waiter_entry,
                           &mock_poll_dev);
    h1 = mk_thread_create_run(1024, TEST_PRIO + 1, concurrent_waiter_entry,
                           &mock2_poll_dev);
    TEST_ASSERT(h0 != NULL && h1 != NULL, "concurrent helpers creation");

    /* 等待两个 helper 都进入 SUSPEND */
    {
        int spin = 0;
        while (spin < 100000) {
            if ((mk_thread_get_status(h0) & MK_THREAD_SUSPEND) &&
                (mk_thread_get_status(h1) & MK_THREAD_SUSPEND))
                break;
            spin++;
        }
        TEST_ASSERT(spin < 100000, "both helpers should enter SUSPEND");
    }

    /* 只唤醒 dev0 → 仅 helper A 应被唤醒 */
    mk_chardev_poll_notify(&mock_poll_dev);

    {
        int spin = 0;
        while (!g_concurrent_woken[0] && spin < 10000) {
            mk_thread_schedule();
            spin++;
        }
        TEST_ASSERT(spin < 10000, "helper A should be woken");
        TEST_ASSERT(g_concurrent_woken[0] == 1, "helper A woken");
        TEST_ASSERT(g_concurrent_woken[1] == 0,
                    "helper B should still be sleeping");
    }

    /* 现在唤醒 dev1 → helper B 应被唤醒 */
    mk_chardev_poll_notify(&mock2_poll_dev);

    {
        int spin = 0;
        while (!g_concurrent_woken[1] && spin < 10000) {
            mk_thread_schedule();
            spin++;
        }
        TEST_ASSERT(spin < 10000, "helper B should be woken");
        TEST_ASSERT(g_concurrent_woken[1] == 1, "helper B woken");
    }

    TEST_ASSERT(g_concurrent_ret[0] == -EINTR, "helper A: -EINTR");
    TEST_ASSERT(g_concurrent_ret[1] == -EINTR, "helper B: -EINTR");

    return 0;
}

static int test_chardev_poll_teardown(void) {
    // 注销设备
    mk_chardev_unregister(&mock_poll_dev);
    mk_chardev_unregister(&mock2_poll_dev);
    mk_chardev_unregister(&mock_nopoll_dev);

    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t poll_tests[] = {
    /* poll 回调基础 */
    {"chardev_poll_with_callback",   test_chardev_poll_with_callback},
    {"chardev_poll_no_callback",     test_chardev_poll_no_callback},
    {"chardev_poll_null",            test_chardev_poll_null},

    /* 唤醒机制 */
    {"poll_notify_single",           test_chardev_poll_notify_single},
    {"poll_notify_multi",            test_chardev_poll_notify_multi},
    {"poll_notify_double",           test_chardev_poll_notify_double},
    {"poll_notify_cycle",            test_chardev_poll_notify_cycle},

    /* 超时 */
    {"poll_timeout",                 test_chardev_poll_timeout},

    /* 安全边界 */
    {"poll_notify_null",             test_chardev_poll_notify_null},
    {"poll_notify_empty",            test_chardev_poll_notify_empty},

    /* 并发 */
    {"poll_concurrent_devices",      test_chardev_poll_concurrent_devices},

    {"poll_teardown",                test_chardev_poll_teardown},
};

test_suite_t poll_test_suite = {
    .name  = "poll",
    .tests = poll_tests,
    .count = ARRARY_LEN(poll_tests),
};
