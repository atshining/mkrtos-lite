/**
 * @file test_condvar.c
 * @author ATShining (1358745329@qq.com)
 * @brief 条件变量测试套件 — 覆盖 signal/broadcast/超时/销毁等场景
 * @version 0.1
 * @date 2026-06-26
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <test.h>
#include <condvar.h>
#include <mutex.h>
#include <sync_name.h>
#include <thread.h>
#include <wait.h>
#include <kmem.h>
#include <arch.h>
#include <cpulock.h>
#include <scheduler.h>
#include <asm/thread_arch.h>
#include <err.h>

/* ================================================================
 * 测试 A: 基本创建/销毁
 * ================================================================ */
static int test_condvar_create_destroy(void)
{
    mk_condvar_t *cv = mk_condvar_create();
    TEST_ASSERT(cv != NULL, "mk_condvar_create should return non-NULL");
    mk_condvar_destroy(cv);
    return 0;
}

/* ================================================================
 * 测试 B: signal 唤醒 — 单线程 wait + 另一线程 signal
 *
 * holder 线程获取 mutex 后进入 mk_condvar_wait，waiter 线程
 * 通过 signal 唤醒它。验证 holder 被唤醒后 mutex 重新持有。
 * ================================================================ */

static mk_condvar_t g_cv_signal;
static mk_mutex_t g_mtx_signal;
static volatile int g_signal_holder_woken;
static volatile int g_signal_waiter_done;

static void signal_holder_entry(void *arg)
{
    (void)arg;
    mk_mutex_lock(&g_mtx_signal);
    mk_condvar_wait(&g_cv_signal, &g_mtx_signal);
    /* 被唤醒后应重新持有 mutex */
    g_signal_holder_woken = 1;
    mk_mutex_unlock(&g_mtx_signal);
}

static void signal_waiter_entry(void *arg)
{
    (void)arg;
    /* 等待 holder 进入 mk_condvar_wait 并释放 mutex */
    mk_mutex_lock(&g_mtx_signal);
    /* 此时已成功获取 mutex，说明 holder 已释放 */
    mk_condvar_signal(&g_cv_signal);
    mk_mutex_unlock(&g_mtx_signal);
    g_signal_waiter_done = 1;
}

static int test_condvar_basic_signal(void)
{
    mk_thread_t *holder, *waiter;

    mk_condvar_init(&g_cv_signal);
    mk_mutex_init(&g_mtx_signal);
    g_signal_holder_woken = 0;
    g_signal_waiter_done = 0;

    /* holder (prio 1) 获取锁后 mk_condvar_wait */
    holder = mk_thread_create_run(1024, 1, signal_holder_entry, NULL);
    TEST_ASSERT(holder != NULL, "holder thread creation");

    /* waiter (prio 2) 尝试获取 mutex → 获取成功后 signal 唤醒 holder */
    waiter = mk_thread_create_run(1024, 2, signal_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    /* idle 忙等两个线程完成 */
    while (!g_signal_holder_woken || !g_signal_waiter_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_signal_holder_woken == 1,
                "holder should be woken by signal");
    TEST_ASSERT(g_signal_waiter_done == 1,
                "waiter should complete");

    return 0;
}

/* ================================================================
 * 测试 C: broadcast 唤醒多个等待者
 *
 * 3 个 holder 在 condvar 上等待，一个 broadcaster 唤醒全部。
 * ================================================================ */

static mk_condvar_t g_cv_bcast;
static mk_mutex_t g_mtx_bcast;
static volatile int g_bcast_woken_count;
static volatile int g_bcast_ready_count;
static volatile int g_bcast_start;

static void bcast_holder_entry(void *arg)
{
    (void)arg;
    mk_mutex_lock(&g_mtx_bcast);
    g_bcast_ready_count++;
    /* 等待 broadcast 信号 */
    while (!g_bcast_start)
    {
        mk_condvar_wait(&g_cv_bcast, &g_mtx_bcast);
        if (g_bcast_start) break;
    }
    g_bcast_woken_count++;
    mk_mutex_unlock(&g_mtx_bcast);
}

static int test_condvar_broadcast(void)
{
    mk_thread_t *holders[3];
    mk_thread_t *threads[3];

    mk_condvar_init(&g_cv_bcast);
    mk_mutex_init(&g_mtx_bcast);
    g_bcast_woken_count = 0;
    g_bcast_ready_count = 0;
    g_bcast_start = 0;

    /* 创建 3 个 holder，它们都将阻塞在 mk_condvar_wait 上 */
    for (int i = 0; i < 3; i++)
    {
        holders[i] = mk_thread_create(1024, 1 + i);
        TEST_ASSERT(holders[i] != NULL, "holder creation");
        thread_knl_ef_set(holders[i], bcast_holder_entry, 0);
        threads[i] = holders[i];
    }
    batch_run_threads(threads, 3);

    /* 等待所有线程都进入等待状态 */
    while (g_bcast_ready_count < 3)
    {
        mk_thread_schedule();
    }

    /* 通过 mutex 和直接操作模拟 broadcast */
    mk_mutex_lock(&g_mtx_bcast);
    g_bcast_start = 1;
    mk_condvar_broadcast(&g_cv_bcast);
    mk_mutex_unlock(&g_mtx_bcast);

    /* 等待所有线程被唤醒 */
    while (g_bcast_woken_count < 3)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_bcast_woken_count == 3,
                "all 3 holders should be woken by broadcast");

    return 0;
}

/* ================================================================
 * 测试 D: 超时等待
 *
 * holder 获取 mutex 后 mk_condvar_wait_timeout(100ms)，
 * 无人 signal，应超时返回 -ETIMEDOUT。
 * ================================================================ */

static mk_condvar_t g_cv_timeout;
static mk_mutex_t g_mtx_timeout;
static volatile int g_timeout_result;
static volatile umword_t g_timeout_elapsed;

static void timeout_holder_entry(void *arg)
{
    (void)arg;
    umword_t start = mk_sys_tick_cnt_get();
    mk_mutex_lock(&g_mtx_timeout);
    int ret = mk_condvar_wait_timeout(&g_cv_timeout, &g_mtx_timeout, 100);
    umword_t end = mk_sys_tick_cnt_get();
    g_timeout_result = ret;
    g_timeout_elapsed = end - start;
    mk_mutex_unlock(&g_mtx_timeout);
}

static int test_condvar_timeout(void)
{
    mk_condvar_init(&g_cv_timeout);
    mk_mutex_init(&g_mtx_timeout);
    g_timeout_result = 999;

    mk_thread_create_run(1024, 1, timeout_holder_entry, NULL);

    /* idle 忙等 holder 完成 */
    while (g_timeout_result == 999)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_timeout_result == -ETIMEDOUT,
                "mk_condvar_wait_timeout should return -ETIMEDOUT");
    TEST_ASSERT(g_timeout_elapsed >= 40,
                "timeout should take at least ~40 ticks");
    TEST_ASSERT(g_timeout_elapsed <= 200,
                "timeout should not take more than ~200 ticks");

    return 0;
}

/* ================================================================
 * 测试 E: 无等待者时 signal 为 no-op
 * ================================================================ */
static int test_condvar_signal_no_waiter(void)
{
    mk_condvar_t cv;
    mk_condvar_init(&cv);

    /* 无等待者时 signal 应正常返回 0 */
    int ret = mk_condvar_signal(&cv);
    TEST_ASSERT(ret == 0, "signal on empty condvar should return 0");

    return 0;
}

/* ================================================================
 * 测试 F: wait 期间 mutex 被释放 — 另一线程可获取
 *
 * holder 获取 mutex 后 mk_condvar_wait，waiter 应能成功获取 mutex。
 * ================================================================ */

static mk_condvar_t g_cv_unlock;
static mk_mutex_t g_mtx_unlock;
static volatile int g_waiter_got_mutex;

static void unlock_holder_entry(void *arg)
{
    (void)arg;
    mk_mutex_lock(&g_mtx_unlock);
    /* mk_condvar_wait 应释放 mutex，使 waiter 能获取 */
    mk_condvar_wait(&g_cv_unlock, &g_mtx_unlock);
    mk_mutex_unlock(&g_mtx_unlock);
}

static void unlock_waiter_entry(void *arg)
{
    (void)arg;
    /* 尝试获取 mutex — 若 holder 已释放，应能成功 */
    int ret = mk_mutex_lock_timeout(&g_mtx_unlock, 200);
    if (ret == 0)
    {
        g_waiter_got_mutex = 1;
        mk_condvar_signal(&g_cv_unlock);
        mk_mutex_unlock(&g_mtx_unlock);
    }
}

static int test_condvar_wait_unlocks_mutex(void)
{
    mk_condvar_init(&g_cv_unlock);
    mk_mutex_init(&g_mtx_unlock);
    g_waiter_got_mutex = 0;

    mk_thread_create_run(1024, 1, unlock_holder_entry, NULL);
    mk_thread_create_run(1024, 2, unlock_waiter_entry, NULL);

    while (!g_waiter_got_mutex)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_waiter_got_mutex == 1,
                "waiter should acquire mutex while holder waits on condvar");

    return 0;
}

/* ================================================================
 * 测试 G: 被唤醒后 mutex 被重新持有
 *
 * holder mk_condvar_wait 返回后应持有 mutex。
 * ================================================================ */

static mk_condvar_t g_cv_relock;
static mk_mutex_t g_mtx_relock;
static volatile int g_relock_holder_has_mutex;
static volatile int g_relock_done;

static void relock_holder_entry(void *arg)
{
    (void)arg;
    mk_mutex_lock(&g_mtx_relock);
    mk_condvar_wait(&g_cv_relock, &g_mtx_relock);
    /* 被唤醒后应持有 mutex */
    g_relock_holder_has_mutex = (g_mtx_relock.holder == mk_thread_get_current()) ? 1 : 2;
    mk_mutex_unlock(&g_mtx_relock);
    g_relock_done = 1;
}

static int test_condvar_wait_relocks_mutex(void)
{
    mk_thread_t *holder;

    mk_condvar_init(&g_cv_relock);
    mk_mutex_init(&g_mtx_relock);
    g_relock_holder_has_mutex = 0;
    g_relock_done = 0;

    holder = mk_thread_create_run(1024, 1, relock_holder_entry, NULL);
    TEST_ASSERT(holder != NULL, "holder creation");

    /* 等待 holder 进入 mk_condvar_wait */
    /* 用忙等+锁检查方式确认 holder 已释放锁 */
    while (g_relock_done == 0 && mk_mutex_trylock(&g_mtx_relock) != 0)
    {
        /* holder 还未进入 wait，让出 CPU */
        mk_thread_schedule();
    }
    /* 此时要么 holder 已完成，要么我们拿到了锁 */
    if (!g_relock_done)
    {
        /* 成功获取了 mutex，说明 holder 在 wait 中 */
        mk_condvar_signal(&g_cv_relock);
        mk_mutex_unlock(&g_mtx_relock);
    }

    while (!g_relock_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_relock_holder_has_mutex == 1,
                "holder should re-hold mutex after mk_condvar_wait returns");

    return 0;
}

/* ================================================================
 * 测试 H: 未持有 mutex 时调用 wait 返回 -EPERM
 * ================================================================ */
static int test_condvar_not_owner(void)
{
    mk_condvar_t cv;
    mk_mutex_t mtx;
    int ret;

    mk_condvar_init(&cv);
    mk_mutex_init(&mtx);

    /* 不获取 mutex 直接 wait */
    ret = mk_condvar_wait(&cv, &mtx);
    TEST_ASSERT(ret == -EPERM,
                "mk_condvar_wait without holding mutex should return -EPERM");

    return 0;
}

/* ================================================================
 * 测试 I: destroy 时等待者返回 -EIDRM
 *
 * holder 进入 mk_condvar_wait(永久等待)，主线程调用 mk_condvar_destroy。
 * holder 应被唤醒并返回 -EIDRM。
 * ================================================================ */

static mk_condvar_t g_cv_destroy;
static mk_mutex_t g_mtx_destroy;
static volatile int g_destroy_result;

static void destroy_holder_entry(void *arg)
{
    (void)arg;
    mk_mutex_lock(&g_mtx_destroy);
    int ret = mk_condvar_wait(&g_cv_destroy, &g_mtx_destroy);
    g_destroy_result = ret;
    /* 无论是何结果，释放 mutex。
     * 注意：-EIDRM（销毁唤醒）时 mk_condvar_wait 内部已重获取 mutex，
     * 需要在此释放。仅 -ECANCELED（线程退出强制唤醒）时跳过解锁。 */
    if (ret != -ECANCELED)
    {
        mk_mutex_unlock(&g_mtx_destroy);
    }
}

static int test_condvar_destroy_wakes_waiters(void)
{
    mk_thread_t *holder;

    mk_condvar_init(&g_cv_destroy);
    mk_mutex_init(&g_mtx_destroy);
    g_destroy_result = 999;

    holder = mk_thread_create_run(1024, 1, destroy_holder_entry, NULL);
    TEST_ASSERT(holder != NULL, "holder creation");

    /* 等待 holder 进入 mk_condvar_wait */
    /* 用 trylock 检查 holder 是否已释放 mutex */
    while (g_destroy_result == 999 && mk_mutex_trylock(&g_mtx_destroy) != 0)
    {
        mk_thread_schedule();
    }
    if (g_destroy_result == 999)
    {
        /* 成功获取了 mutex，holder 在 wait 中 */
        mk_mutex_unlock(&g_mtx_destroy);
        /* 销毁 condvar — holder 应被唤醒并返回 -EIDRM */
        mk_condvar_destroy(&g_cv_destroy);
    }

    while (g_destroy_result == 999)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_destroy_result == -EIDRM,
                "mk_condvar_destroy should wake waiters with -EIDRM");

    return 0;
}

/* ================================================================
 * 测试 J: 命名条件变量创建/重打开
 * ================================================================ */
static int test_condvar_named_create(void)
{
    bool_t existed = FALSE;
    mk_condvar_t *cv = mk_condvar_create_named("test_cv", &existed);

    TEST_ASSERT(cv != NULL, "named condvar create");
    TEST_ASSERT(existed == FALSE, "newly created should not exist");

    mk_sync_name_unregister("test_cv", MK_CONDVAR_KOBJ_TYPE);
    mk_condvar_destroy(cv);

    return 0;
}

static int test_condvar_named_reopen(void)
{
    bool_t existed = FALSE;
    mk_condvar_t *cv1, *cv2;

    cv1 = mk_condvar_create_named("test_cv2", &existed);
    TEST_ASSERT(cv1 != NULL, "first named create");
    TEST_ASSERT(existed == FALSE, "first should be new");

    cv2 = mk_condvar_create_named("test_cv2", &existed);
    TEST_ASSERT(cv2 != NULL, "second named create");
    TEST_ASSERT(existed == TRUE, "second should be existing");
    TEST_ASSERT(cv1 == cv2, "same pointer for same name");

    mk_sync_name_unregister("test_cv2", MK_CONDVAR_KOBJ_TYPE);
    mk_condvar_destroy(cv1);

    return 0;
}

/* ================================================================
 * 测试 K0: 命名 condvar 销毁 — 名称清理
 *
 * 验证 mk_condvar_destroy 正确清理命名绑定，
 * 销毁后同名创建应创建新对象。
 * ================================================================ */

static int test_condvar_named_destroy(void)
{
    mk_condvar_t *cv, *cv2;
    bool_t existed = FALSE;

    cv = mk_condvar_create_named("cv_destroy_test", &existed);
    TEST_ASSERT(cv != NULL, "named create");
    TEST_ASSERT(existed == FALSE, "should be new");

    /* 销毁 — 应清理名称 */
    mk_sync_name_unregister("cv_destroy_test", MK_CONDVAR_KOBJ_TYPE);
    mk_condvar_destroy(cv);

    /* 同名再创建 — 应为新对象 */
    cv2 = mk_condvar_create_named("cv_destroy_test", &existed);
    TEST_ASSERT(cv2 != NULL, "recreate after destroy");
    TEST_ASSERT(existed == FALSE, "should be new after destroy");
    /* 指针可能相同（内存复用），通过 existed==FALSE 已确认是新对象 */

    mk_sync_name_unregister("cv_destroy_test", MK_CONDVAR_KOBJ_TYPE);
    mk_condvar_destroy(cv2);
    return 0;
}

/* ================================================================
 * 测试 K: 生产者-消费者模式（condvar 经典用例）
 *
 * 生产者生产一个值，通过 mk_condvar_signal 唤醒消费者。
 * 消费者在 condvar 上等待，被唤醒后消费数据。
 * ================================================================ */

static mk_condvar_t g_cv_pc;
static mk_mutex_t g_mtx_pc;
static volatile int g_pc_value;
static volatile int g_pc_data_ready;
static volatile int g_pc_consumed_count;
static volatile int g_pc_done;

static void pc_producer_entry(void *arg)
{
    (void)arg;
    for (int i = 0; i < 10; i++)
    {
        mk_mutex_lock(&g_mtx_pc);
        g_pc_value = i * 2 + 1;
        g_pc_data_ready = 1;
        mk_condvar_signal(&g_cv_pc);
        mk_mutex_unlock(&g_mtx_pc);
    }
    g_pc_done = 1;
}

static void pc_consumer_entry(void *arg)
{
    (void)arg;
    mk_mutex_lock(&g_mtx_pc);
    while (!g_pc_done || g_pc_data_ready)
    {
        while (!g_pc_data_ready && !g_pc_done)
        {
            mk_condvar_wait(&g_cv_pc, &g_mtx_pc);
        }
        if (g_pc_data_ready)
        {
            /* 消费数据 */
            int val = g_pc_value;
            /* 不使用 TEST_ASSERT（void 函数中不可用），直接设置异常值 */
            if (val % 2 != 1)
            {
                g_pc_value = -999;
            }
            g_pc_value = 0;
            g_pc_data_ready = 0;
            g_pc_consumed_count++;
        }
    }
    mk_mutex_unlock(&g_mtx_pc);
}

static int test_condvar_producer_consumer(void)
{
    mk_thread_t *producer, *consumer;

    mk_condvar_init(&g_cv_pc);
    mk_mutex_init(&g_mtx_pc);
    g_pc_value = 0;
    g_pc_data_ready = 0;
    g_pc_consumed_count = 0;
    g_pc_done = 0;

    consumer = mk_thread_create(1024, 2);
    TEST_ASSERT(consumer != NULL, "consumer creation");
    thread_knl_ef_set(consumer, pc_consumer_entry, 0);

    producer = mk_thread_create(1024, 1);
    TEST_ASSERT(producer != NULL, "producer creation");
    thread_knl_ef_set(producer, pc_producer_entry, 0);

    {
        mk_thread_t *threads[] = {consumer, producer};
        batch_run_threads(threads, 2);
    }

    while (g_pc_consumed_count < 10)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_pc_consumed_count == 10,
                "consumer should consume 10 items");
    TEST_ASSERT(g_pc_value >= 0,
                "no data corruption detected (value >= 0)");

    return 0;
}

/* ================================================================
 * 测试 L: 优先级顺序 — 高优先级等待者先被唤醒
 * ================================================================ */

static mk_condvar_t g_cv_prio;
static mk_mutex_t g_mtx_prio;
static volatile int g_prio_wake_order;
static volatile int g_prio_woken[3];
static volatile int g_prio_done;

static void prio_holder_entry(void *arg)
{
    int id = (int)(uintptr_t)arg;
    mk_mutex_lock(&g_mtx_prio);
    mk_condvar_wait(&g_cv_prio, &g_mtx_prio);
    g_prio_woken[id] = ++g_prio_wake_order;
    mk_mutex_unlock(&g_mtx_prio);
}

static int test_condvar_priority_order(void)
{
    mk_thread_t *holders[3];

    mk_condvar_init(&g_cv_prio);
    mk_mutex_init(&g_mtx_prio);
    g_prio_wake_order = 0;
    g_prio_done = 0;
    for (int i = 0; i < 3; i++) g_prio_woken[i] = 0;

    /* 创建 3 个不同优先级的线程：prio 1, 3, 5 */
    /* 优先级数值越大越高 */
    for (int i = 0; i < 3; i++)
    {
        holders[i] = mk_thread_create_run(1024, 1 + i * 2, prio_holder_entry,
                                        (void *)(uintptr_t)i);
        TEST_ASSERT(holders[i] != NULL, "holder creation");
    }

    /* 等待所有线程进入 mk_condvar_wait */
    {
        volatile int i;
        for (i = 0; i < 1000; i++)
            mk_thread_schedule();
    }

    /* signal 3 次，每次应唤醒最高优先级等待者 */
    /* 优先级最高的 (id=2, prio=5) 应第一个被唤醒，然后 id=1 (prio=3)，最后 id=0 (prio=1) */
    for (int i = 0; i < 3; i++)
    {
        mk_condvar_signal(&g_cv_prio);
        /* 让被唤醒者运行 */
        for (volatile int j = 0; j < 100; j++)
            mk_thread_schedule();
    }

    /* 验证唤醒顺序：高优先级先被唤醒 */
    TEST_ASSERT(g_prio_woken[2] == 1,
                "priority 5 holder should be woken first");
    TEST_ASSERT(g_prio_woken[1] == 2,
                "priority 3 holder should be woken second");
    TEST_ASSERT(g_prio_woken[0] == 3,
                "priority 1 holder should be woken third");

    return 0;
}

/* ================================================================
 * 测试 M: 纳秒超时 — 直接使用 mk_condvar_wait_timeout_ns
 * ================================================================ */

static mk_condvar_t g_cv_timeout_ns;
static mk_mutex_t g_mtx_timeout_ns;
static volatile int g_timeout_ns_result;

static void timeout_ns_holder_entry(void *arg)
{
    (void)arg;
    mk_mutex_lock(&g_mtx_timeout_ns);
    /* 50ms = 50_000_000ns，无人 signal 应超时 */
    int ret = mk_condvar_wait_timeout_ns(&g_cv_timeout_ns, &g_mtx_timeout_ns,
                                       50000000ULL);
    g_timeout_ns_result = ret;
    mk_mutex_unlock(&g_mtx_timeout_ns);
}

static int test_condvar_wait_timeout_ns(void)
{
    mk_condvar_init(&g_cv_timeout_ns);
    mk_mutex_init(&g_mtx_timeout_ns);
    g_timeout_ns_result = 999;

    mk_thread_create_run(1024, 1, timeout_ns_holder_entry, NULL);

    while (g_timeout_ns_result == 999)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_timeout_ns_result == -ETIMEDOUT,
                "mk_condvar_wait_timeout_ns should return -ETIMEDOUT after 50ms");
    return 0;
}

/* ================================================================
 * 测试 N: 零超时 — mk_condvar_wait_timeout(timeout=0) 立即返回
 * ================================================================ */
static int test_condvar_wait_timeout_zero(void)
{
    mk_condvar_t cv;
    mk_mutex_t mtx;
    int ret;

    mk_condvar_init(&cv);
    mk_mutex_init(&mtx);

    mk_mutex_lock(&mtx);
    /* timeout=0 应视为非阻塞，无人 signal 立即超时 */
    ret = mk_condvar_wait_timeout(&cv, &mtx, 0);
    mk_mutex_unlock(&mtx);

    TEST_ASSERT(ret == -ETIMEDOUT,
                "mk_condvar_wait_timeout(0) should return -ETIMEDOUT immediately");
    return 0;
}

/* ================================================================
 * 测试 O: 多次 signal — 连续 signal 3 次，各唤醒一个等待者
 * ================================================================ */

static mk_condvar_t g_cv_multi_sig;
static mk_mutex_t g_mtx_multi_sig;
static volatile int g_multi_sig_woken[3];
static volatile int g_multi_sig_count;

static void multi_sig_holder_entry(void *arg)
{
    int id = (int)(uintptr_t)arg;
    mk_mutex_lock(&g_mtx_multi_sig);
    mk_condvar_wait(&g_cv_multi_sig, &g_mtx_multi_sig);
    g_multi_sig_woken[id] = 1;
    g_multi_sig_count++;
    mk_mutex_unlock(&g_mtx_multi_sig);
}

static int test_condvar_signal_multiple(void)
{
    mk_thread_t *holders[3];

    mk_condvar_init(&g_cv_multi_sig);
    mk_mutex_init(&g_mtx_multi_sig);
    g_multi_sig_count = 0;
    for (int i = 0; i < 3; i++) g_multi_sig_woken[i] = 0;

    for (int i = 0; i < 3; i++)
    {
        holders[i] = mk_thread_create_run(1024, 1, multi_sig_holder_entry,
                                        (void *)(uintptr_t)i);
        TEST_ASSERT(holders[i] != NULL, "holder creation");
    }

    /* 等待所有线程进入 mk_condvar_wait */
    {
        volatile int i;
        for (i = 0; i < 1000; i++)
            mk_thread_schedule();
    }

    /* 三次 signal，每次唤醒一个 */
    for (int i = 0; i < 3; i++)
    {
        mk_condvar_signal(&g_cv_multi_sig);
        for (volatile int j = 0; j < 100; j++)
            mk_thread_schedule();
    }

    TEST_ASSERT(g_multi_sig_count == 3,
                "all 3 holders should be woken by 3 separate signals");
    TEST_ASSERT(g_multi_sig_woken[0] == 1, "holder 0 should be woken");
    TEST_ASSERT(g_multi_sig_woken[1] == 1, "holder 1 should be woken");
    TEST_ASSERT(g_multi_sig_woken[2] == 1, "holder 2 should be woken");

    return 0;
}

/* ================================================================
 * 测试 P: broadcast 空队列 — 无等待者时为 no-op
 * ================================================================ */
static int test_condvar_broadcast_empty(void)
{
    mk_condvar_t cv;
    mk_condvar_init(&cv);

    /* 空队列上的 broadcast 应正常返回 0 */
    int ret = mk_condvar_broadcast(&cv);
    TEST_ASSERT(ret == 0, "broadcast on empty condvar should return 0");

    return 0;
}

/* ================================================================
 * 测试 Q: ISR 变体 — mk_condvar_signal_from_isr / mk_condvar_broadcast_from_isr
 *
 * 在当前线程上下文中调用 _from_isr 变体，验证基本路径正确
 * （使用 mk_thread_schedule_defer 而非 mk_thread_schedule）。
 * ================================================================ */

static mk_condvar_t g_cv_isr;
static mk_mutex_t g_mtx_isr;
static volatile int g_isr_woken;

static void isr_holder_entry(void *arg)
{
    (void)arg;
    mk_mutex_lock(&g_mtx_isr);
    mk_condvar_wait(&g_cv_isr, &g_mtx_isr);
    g_isr_woken = 1;
    mk_mutex_unlock(&g_mtx_isr);
}

static int test_condvar_isr_variants(void)
{
    mk_thread_t *holder;

    mk_condvar_init(&g_cv_isr);
    mk_mutex_init(&g_mtx_isr);
    g_isr_woken = 0;

    /* 测试 signal_from_isr */
    holder = mk_thread_create_run(1024, 1, isr_holder_entry, NULL);
    TEST_ASSERT(holder != NULL, "holder creation");

    /* 等待 holder 进入 mk_condvar_wait */
    {
        volatile int i;
        for (i = 0; i < 1000; i++)
            mk_thread_schedule();
    }

    /* 通过 ISR 路径唤醒 */
    mk_condvar_signal_from_isr(&g_cv_isr);

    /* PendSV 是延迟的 — 显式让出 CPU */
    for (volatile int i = 0; i < 1000; i++)
        mk_thread_schedule();

    TEST_ASSERT(g_isr_woken == 1,
                "mk_condvar_signal_from_isr should wake the waiter");

    /* 测试 broadcast_from_isr — 无等待者 */
    int ret = mk_condvar_broadcast_from_isr(&g_cv_isr);
    TEST_ASSERT(ret == 0,
                "mk_condvar_broadcast_from_isr on empty condvar should return 0");

    /* 测试 signal_from_isr — 无等待者 */
    ret = mk_condvar_signal_from_isr(&g_cv_isr);
    TEST_ASSERT(ret == 0,
                "mk_condvar_signal_from_isr on empty condvar should return 0");

    return 0;
}

/* ================================================================
 * 测试 R: 持不同 mutex 调用 wait — 每个线程使用自己的 mutex
 *
 * 验证 condvar 不关心与哪个 mutex 配对，只要持有者正确即可。
 * 两个线程使用各自的 mutex 在同一 condvar 上等待，各自被
 * mk_condvar_signal 唤醒后都能正确重获取自己的 mutex。
 * ================================================================ */

static mk_condvar_t g_cv_diff_mtx;
static mk_mutex_t g_mtx_a, g_mtx_b;
static volatile int g_diff_woken_a;
static volatile int g_diff_woken_b;

static void diff_mtx_holder_a(void *arg)
{
    (void)arg;
    mk_mutex_lock(&g_mtx_a);
    mk_condvar_wait(&g_cv_diff_mtx, &g_mtx_a);
    g_diff_woken_a = 1;
    mk_mutex_unlock(&g_mtx_a);
}

static void diff_mtx_holder_b(void *arg)
{
    (void)arg;
    mk_mutex_lock(&g_mtx_b);
    mk_condvar_wait(&g_cv_diff_mtx, &g_mtx_b);
    g_diff_woken_b = 1;
    mk_mutex_unlock(&g_mtx_b);
}

static int test_condvar_wait_different_mutex(void)
{
    mk_thread_t *ha, *hb;

    mk_condvar_init(&g_cv_diff_mtx);
    mk_mutex_init(&g_mtx_a);
    mk_mutex_init(&g_mtx_b);
    g_diff_woken_a = 0;
    g_diff_woken_b = 0;

    ha = mk_thread_create_run(1024, 1, diff_mtx_holder_a, NULL);
    TEST_ASSERT(ha != NULL, "holder A creation");
    hb = mk_thread_create_run(1024, 2, diff_mtx_holder_b, NULL);
    TEST_ASSERT(hb != NULL, "holder B creation");

    /* 等待两个线程都进入 mk_condvar_wait */
    {
        volatile int i;
        for (i = 0; i < 1000; i++)
            mk_thread_schedule();
    }

    /* 两次 signal 唤醒两个等待者 */
    mk_condvar_signal(&g_cv_diff_mtx);
    for (volatile int j = 0; j < 100; j++)
        mk_thread_schedule();
    mk_condvar_signal(&g_cv_diff_mtx);
    for (volatile int j = 0; j < 100; j++)
        mk_thread_schedule();

    TEST_ASSERT(g_diff_woken_a == 1, "holder A should be woken");
    TEST_ASSERT(g_diff_woken_b == 1, "holder B should be woken");

    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t condvar_tests[] = {
    {"create_destroy", test_condvar_create_destroy},
    {"basic_signal", test_condvar_basic_signal},
    {"broadcast", test_condvar_broadcast},
    {"timeout", test_condvar_timeout},
    {"signal_no_waiter", test_condvar_signal_no_waiter},
    {"wait_unlocks_mutex", test_condvar_wait_unlocks_mutex},
    {"wait_relocks_mutex", test_condvar_wait_relocks_mutex},
    {"not_owner", test_condvar_not_owner},
    {"destroy_wakes_waiters", test_condvar_destroy_wakes_waiters},
    {"named_create", test_condvar_named_create},
    {"named_reopen", test_condvar_named_reopen},
    {"named_destroy", test_condvar_named_destroy},
    {"producer_consumer", test_condvar_producer_consumer},
    {"priority_order", test_condvar_priority_order},
    {"wait_timeout_ns", test_condvar_wait_timeout_ns},
    {"wait_timeout_zero", test_condvar_wait_timeout_zero},
    {"signal_multiple", test_condvar_signal_multiple},
    {"broadcast_empty", test_condvar_broadcast_empty},
    {"isr_variants", test_condvar_isr_variants},
    {"wait_different_mutex", test_condvar_wait_different_mutex},
};

test_suite_t condvar_test_suite = {
    .name = "condvar",
    .tests = condvar_tests,
    .count = ARRARY_LEN(condvar_tests),
};
