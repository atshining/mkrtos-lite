/**
 * @file test_mutex.c
 * @author ATShining (1358745329@qq.com)
 * @brief 互斥锁测试套件 — 覆盖基本操作、超时、优先级继承等场景
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <test.h>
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
 * 测试 A: 基本加锁/解锁
 * ================================================================ */
static int test_mutex_basic(void)
{
    mk_mutex_t mtx;
    mk_mutex_init(&mtx);

    int ret = mk_mutex_lock(&mtx);
    TEST_ASSERT(ret == 0, "mk_mutex_lock on free mutex should succeed");
    TEST_ASSERT(mtx.holder == mk_thread_get_current(), "holder should be current");

    ret = mk_mutex_unlock(&mtx);
    TEST_ASSERT(ret == 0, "mk_mutex_unlock should succeed");
    TEST_ASSERT(mtx.holder == NULL, "mutex should be free after unlock");

    return 0;
}

/* ================================================================
 * 测试 B: trylock 空闲互斥锁
 * ================================================================ */
static int test_mutex_trylock_free(void)
{
    mk_mutex_t mtx;
    mk_mutex_init(&mtx);

    int ret = mk_mutex_trylock(&mtx);
    TEST_ASSERT(ret == 0, "mk_mutex_trylock on free mutex should succeed");
    TEST_ASSERT(mtx.holder == mk_thread_get_current(), "holder should be current");

    mk_mutex_unlock(&mtx);
    return 0;
}

/* ================================================================
 * 测试 C: trylock 已持有的互斥锁
 * ================================================================ */
static int test_mutex_trylock_held(void)
{
    mk_mutex_t mtx;
    mk_mutex_init(&mtx);

    mk_mutex_lock(&mtx);
    int ret = mk_mutex_trylock(&mtx);
    TEST_ASSERT(ret == -EBUSY, "mk_mutex_trylock on held mutex should return -EBUSY");

    mk_mutex_unlock(&mtx);
    return 0;
}

/* ================================================================
 * 测试 D: 死锁检测
 * ================================================================ */
static int test_mutex_deadlock(void)
{
    mk_mutex_t mtx;
    mk_mutex_init(&mtx);

    mk_mutex_lock(&mtx);
    int ret = mk_mutex_lock(&mtx);
    TEST_ASSERT(ret == -EDEADLK, "double lock should return -EDEADLK");

    mk_mutex_unlock(&mtx);
    return 0;
}

/* ================================================================
 * 测试 E: 动态创建/销毁
 * ================================================================ */
static int test_mutex_create_destroy(void)
{
    mk_mutex_t *mtx = mk_mutex_create();
    TEST_ASSERT(mtx != NULL, "mk_mutex_create should return non-NULL");

    int ret = mk_mutex_lock(mtx);
    TEST_ASSERT(ret == 0, "lock on created mutex should succeed");

    ret = mk_mutex_unlock(mtx);
    TEST_ASSERT(ret == 0, "unlock on created mutex should succeed");

    mk_mutex_destroy(mtx);
    return 0;
}

/* ================================================================
 * 测试 F: 超时 — 独立等待者线程超时
 *
 * idle 线程永不挂起。创建 holder (prio 1) 加锁后挂起，
 * 再创建 waiter (prio 2) 执行 mk_mutex_lock_timeout(100) 阻塞等待。
 * idle 忙等 waiter 结果。超时后 waiter 记录结果并退出。
 * ================================================================ */

static mk_mutex_t g_timeout_mutex;
static volatile int g_holder_got_lock;
static volatile int g_waiter_result;
static volatile int g_waiter_done;
static umword_t g_waiter_elapsed;

static void holder_suspend_entry(void *arg)
{
    (void)arg;
    mk_mutex_lock(&g_timeout_mutex);
    g_holder_got_lock = 1;
    mk_thread_suspend(); /* 持有锁并挂起，等待测试结束后被唤醒 */
    mk_mutex_unlock(&g_timeout_mutex);
    /* 函数返回触发 thread_exit_arch → 僵尸队列 → 自动回收资源 */
}

static void timeout_waiter_entry(void *arg)
{
    (void)arg;
    umword_t start = mk_sys_tick_cnt_get();
    int ret = mk_mutex_lock_timeout(&g_timeout_mutex, 100);
    umword_t end = mk_sys_tick_cnt_get();

    g_waiter_result = ret;
    g_waiter_elapsed = end - start;
    g_waiter_done = 1;
}

static int test_mutex_timeout(void)
{
    mk_thread_t *holder, *waiter;

    mk_mutex_init(&g_timeout_mutex);
    g_holder_got_lock = 0;
    g_waiter_done = 0;

    /* 1. holder (prio 1) 获取锁后挂起 */
    holder = mk_thread_create_run(1024, 1, holder_suspend_entry, NULL);
    TEST_ASSERT(holder != NULL, "holder thread creation");
    TEST_ASSERT(g_holder_got_lock == 1, "holder should have acquired lock");

    /* 2. waiter (prio 2) 带 100ms 超时尝试加锁，将阻塞 */
    waiter = mk_thread_create_run(1024, 2, timeout_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    /* 3. idle 忙等 waiter 完成（不能再阻塞 idle） */
    while (!g_waiter_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_waiter_result == -ETIMEDOUT,
                "mk_mutex_lock_timeout should return -ETIMEDOUT");
    TEST_ASSERT(g_waiter_elapsed >= 40,
                "timeout should take at least ~40 ticks");
    TEST_ASSERT(g_waiter_elapsed <= 200,
                "timeout should not take more than ~200 ticks");

    /* 唤醒 holder 线程：unlock → return → thread_exit_arch → 自动回收 */
    mk_thread_force_wakeup(holder);
    for (volatile int i = 0; i < 1000; i++)
        mk_thread_schedule();

    return 0;
}

/* ================================================================
 * 测试 G: 超时后锁状态验证
 *
 * 超时返回后，互斥锁仍由原持有者持有，超时线程不是持有者。
 * ================================================================ */

static int test_mutex_timeout_state(void)
{
    mk_thread_t *holder, *waiter;
    mk_thread_t *cur = mk_thread_get_current();

    mk_mutex_init(&g_timeout_mutex);
    g_holder_got_lock = 0;
    g_waiter_done = 0;

    holder = mk_thread_create_run(1024, 1, holder_suspend_entry, NULL);
    TEST_ASSERT(holder != NULL, "holder thread creation");

    waiter = mk_thread_create_run(1024, 2, timeout_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    while (!g_waiter_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_waiter_result == -ETIMEDOUT, "should timeout");
    TEST_ASSERT(g_timeout_mutex.holder == holder,
                "mutex should still be held by original holder after timeout");
    TEST_ASSERT(g_timeout_mutex.holder != cur,
                "mutex should NOT be held by idle thread");

    /* 唤醒 holder 线程：unlock → return → thread_exit_arch → 自动回收 */
    mk_thread_force_wakeup(holder);
    for (volatile int i = 0; i < 1000; i++)
        mk_thread_schedule();

    return 0;
}

/* ================================================================
 * 测试 H: 优先级继承 — 验证优先级提升
 *
 * 测试线程获取锁后，创建一个更高优先级的线程来触发 PI。
 * 该线程尝试加锁时阻塞，PI 将测试线程的优先级提升至等待者的级别。
 * 验证提升前后的优先级变化。
 *
 * 注意：mk_thread_set_prio 不能用于已在就绪队列中的线程
 * （不会自动迁移到正确的优先级链表）。
 * 但由于测试线程是 cur_sche（正在运行），优先级变更不会触发
 * 链表迁移问题，只要后续不调用 mk_scheduler_del 即可。
 * ================================================================ */

static mk_mutex_t g_pi_mutex;
static volatile int g_pi_waiter_blocked;

static void pi_waiter_entry(void *arg)
{
    (void)arg;
    /*
     * 对 g_pi_mutex 加锁 — 测试线程已持有该锁，
     * 因此此处会阻塞并触发优先级继承。
     */
    mk_mutex_lock(&g_pi_mutex);
    /* 被唤醒后立即释放 */
    mk_mutex_unlock(&g_pi_mutex);
    g_pi_waiter_blocked = 2;
}

static int test_mutex_priority_inheritance(void)
{
    mk_thread_t *cur = mk_thread_get_current();
    mk_thread_t *waiter;
    int orig_prio, boosted_prio, restored_prio;

    mk_mutex_init(&g_pi_mutex);
    g_pi_waiter_blocked = 0;

    /* 记录测试线程的原始优先级 */
    orig_prio = mk_thread_get_prio(cur);

    /* 测试线程先获取锁 */
    int ret = mk_mutex_lock(&g_pi_mutex);
    TEST_ASSERT(ret == 0, "test thread should acquire mutex");

    /*
     * 创建更高优先级的 waiter。
     * waiter (prio 3) > test (prio 0)，创建后立即运行。
     * waiter 尝试 mk_mutex_lock → 阻塞 → PI 提升 test 至 3。
     */
    waiter = mk_thread_create_run(1024, 3, pi_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation should succeed");

    /* waiter 已阻塞，PI 应已提升当前线程的优先级 */
    boosted_prio = mk_thread_get_prio(cur);
    TEST_ASSERT(boosted_prio == 3,
                "PI should boost holder priority to waiter's priority (3)");

    /* 验证原始优先级被保存 */
    TEST_ASSERT(cur->original_prio == orig_prio,
                "original priority should be preserved");

    /* 释放锁 — waiter 将获取并释放，然后退出 */
    ret = mk_mutex_unlock(&g_pi_mutex);
    TEST_ASSERT(ret == 0, "unlock should succeed");

    /* 解锁后优先级应恢复到原始值 */
    restored_prio = mk_thread_get_prio(cur);
    TEST_ASSERT(restored_prio == orig_prio,
                "priority should be restored to original after unlock");

    return 0;
}

/* ================================================================
 * 测试 I: 多线程竞争
 *
 * 3 个同优先级线程竞争同一互斥锁，各自原子递增计数器。
 * 同优先级下调度器采用轮转调度，每个线程都能获得执行机会。
 * ================================================================ */

static mk_mutex_t g_contend_mutex;
static volatile int g_contend_counter;

static void contender_entry(void *arg)
{
    (void)arg;
    int i = 1000;

    while (i--)
    {
        mk_mutex_lock(&g_contend_mutex);
        g_contend_counter++;
        mk_mutex_unlock(&g_contend_mutex);
    }
}

static int test_mutex_contention(void)
{
    mk_thread_t *t1, *t2, *t3;
    mk_thread_t *threads[3];

    mk_mutex_init(&g_contend_mutex);
    g_contend_counter = 0;

    t1 = mk_thread_create(1024, 3);
    t2 = mk_thread_create(1024, 3);
    t3 = mk_thread_create(1024, 3);

    TEST_ASSERT(t1 != NULL, "contender 1 creation");
    TEST_ASSERT(t2 != NULL, "contender 2 creation");
    TEST_ASSERT(t3 != NULL, "contender 3 creation");

    thread_knl_ef_set(t1, contender_entry, 0);
    thread_knl_ef_set(t2, contender_entry, 0);
    thread_knl_ef_set(t3, contender_entry, 0);

    threads[0] = t1;
    threads[1] = t2;
    threads[2] = t3;
    batch_run_threads(threads, 3);

    while (g_contend_counter < 3 * 1000)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_contend_counter == 3 * 1000,
                "counter should equal 3 after all contenders run");
    return 0;
}

/* ================================================================
 * 测试 H: 命名互斥锁（跨进程共享基础）
 * ================================================================ */

/**
 * @brief 创建命名互斥锁，验证基本加锁/解锁
 */
static int test_mutex_named_create(void)
{
    bool_t existed = FALSE;
    mk_mutex_t *mtx = mk_mutex_create_named("test_mtx", &existed);

    TEST_ASSERT(mtx != NULL, "named mutex create");
    TEST_ASSERT(existed == FALSE, "newly created should not exist");

    /* 加锁 */
    int ret = mk_mutex_lock(mtx);
    TEST_ASSERT(ret == 0, "named mutex lock");

    /* 解锁 */
    ret = mk_mutex_unlock(mtx);
    TEST_ASSERT(ret == 0, "named mutex unlock");

    /* 清理：解除名称绑定 + 销毁 */
    mk_sync_name_unregister("test_mtx", MK_MUTEX_KOBJ_TYPE);
    mk_mutex_destroy(mtx);

    return 0;
}

/**
 * @brief 同名创建返回已存在对象
 */
static int test_mutex_named_reopen(void)
{
    bool_t existed = FALSE;
    mk_mutex_t *mtx1, *mtx2;

    /* 第一次创建 */
    mtx1 = mk_mutex_create_named("test_mtx2", &existed);
    TEST_ASSERT(mtx1 != NULL, "first named create");
    TEST_ASSERT(existed == FALSE, "first should be new");

    /* 第二次创建 — 应该返回同一个对象 */
    mtx2 = mk_mutex_create_named("test_mtx2", &existed);
    TEST_ASSERT(mtx2 != NULL, "second named create");
    TEST_ASSERT(existed == TRUE, "second should be existing");
    TEST_ASSERT(mtx1 == mtx2, "same pointer for same name");

    /* 通过 mtx1 加锁，mtx2 应该看到已锁定 */
    int ret = mk_mutex_lock(mtx1);
    TEST_ASSERT(ret == 0, "lock via mtx1");

    ret = mk_mutex_trylock(mtx2);
    TEST_ASSERT(ret == -EBUSY, "trylock via mtx2 should be busy");

    /* 解锁 */
    ret = mk_mutex_unlock(mtx1);
    TEST_ASSERT(ret == 0, "unlock via mtx1");

    /* 清理 */
    mk_sync_name_unregister("test_mtx2", MK_MUTEX_KOBJ_TYPE);
    mk_mutex_destroy(mtx1);

    return 0;
}

/* ================================================================
 * 测试 L: destroy 唤醒等待者 — 返回 -EIDRM
 *
 * waiter 永久等待 mutex，主线程 mk_mutex_destroy 应唤醒
 * waiter 并返回 -EIDRM。与 condvar/semaphore/rwlock 一致的销毁语义。
 * ================================================================ */

static mk_mutex_t g_destroy_mtx;
static volatile int g_destroy_waiter_result;
static volatile int g_destroy_waiter_done;

static void mtx_destroy_waiter_entry(void *arg)
{
    (void)arg;
    int ret = mk_mutex_lock(&g_destroy_mtx);
    g_destroy_waiter_result = ret;
    g_destroy_waiter_done = 1;
}

static int test_mutex_destroy_wakes_waiters(void)
{
    mk_thread_t *waiter;

    mk_mutex_init(&g_destroy_mtx);

    /* 主线程先持有 mutex */
    mk_mutex_lock(&g_destroy_mtx);
    g_destroy_waiter_result = 999;
    g_destroy_waiter_done = 0;

    /* waiter (prio 2) 尝试获取已持有的 mutex → 阻塞 */
    waiter = mk_thread_create_run(1024, 2, mtx_destroy_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    /* 等待 waiter 进入阻塞 */
    for (volatile int i = 0; i < 1000; i++)
    {
        mk_thread_schedule();
    }

    /* 销毁互斥锁 — waiter 应被唤醒并返回 -EIDRM */
    mk_mutex_destroy(&g_destroy_mtx);

    while (!g_destroy_waiter_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_destroy_waiter_result == -EIDRM,
                "mk_mutex_destroy should wake waiters with -EIDRM");

    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t mutex_tests[] = {
    {"basic_lock_unlock", test_mutex_basic},
    {"trylock_free", test_mutex_trylock_free},
    {"trylock_held", test_mutex_trylock_held},
    {"deadlock_detect", test_mutex_deadlock},
    {"create_destroy", test_mutex_create_destroy},
    {"timeout_basic", test_mutex_timeout},
    {"timeout_state", test_mutex_timeout_state},
    {"priority_inheritance", test_mutex_priority_inheritance},
    {"contention", test_mutex_contention},
    {"named_create", test_mutex_named_create},
    {"named_reopen", test_mutex_named_reopen},
    {"destroy_wakes_waiters", test_mutex_destroy_wakes_waiters},
};

test_suite_t mutex_test_suite = {
    .name = "mutex",
    .tests = mutex_tests,
    .count = ARRARY_LEN(mutex_tests),
};
