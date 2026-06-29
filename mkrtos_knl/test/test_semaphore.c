/**
 * @file test_semaphore.c
 * @author ATShining (1358745329@qq.com)
 * @brief 信号量测试套件 — 覆盖基本操作、超时、竞争等场景
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <test.h>
#include <semaphore.h>
#include <sync_name.h>
#include <thread.h>
#include <kmem.h>
#include <arch.h>
#include <cpulock.h>
#include <scheduler.h>
#include <asm/thread_arch.h>
#include <err.h>

/* ================================================================
 * 测试 A: 基本 post/wait
 * ================================================================ */
static int test_sem_basic(void)
{
    semaphore_t sem;
    sem_init(&sem, 1, 5);

    /* 初始 count = 1 */
    TEST_ASSERT(sem_get_count(&sem) == 1, "initial count should be 1");

    /* wait 后 count = 0 */
    int ret = sem_wait(&sem);
    TEST_ASSERT(ret == 0, "sem_wait should succeed");
    TEST_ASSERT(sem_get_count(&sem) == 0, "count should be 0 after wait");

    /* post 后 count = 1 */
    ret = sem_post(&sem);
    TEST_ASSERT(ret == 0, "sem_post should succeed");
    TEST_ASSERT(sem_get_count(&sem) == 1, "count should be 1 after post");

    return 0;
}

/* ================================================================
 * 测试 B: 计数为 0 时 trywait 失败
 * ================================================================ */
static int test_sem_trywait_fail(void)
{
    semaphore_t sem;
    sem_init(&sem, 0, 5);

    int ret = sem_trywait(&sem);
    TEST_ASSERT(ret == -EAGAIN, "sem_trywait on zero-count should return -EAGAIN");
    TEST_ASSERT(sem_get_count(&sem) == 0, "count should remain 0");

    return 0;
}

/* ================================================================
 * 测试 C: trywait 成功
 * ================================================================ */
static int test_sem_trywait_success(void)
{
    semaphore_t sem;
    sem_init(&sem, 2, 5);

    int ret = sem_trywait(&sem);
    TEST_ASSERT(ret == 0, "sem_trywait with count=2 should succeed");
    TEST_ASSERT(sem_get_count(&sem) == 1, "count should be 1 after trywait");

    return 0;
}

/* ================================================================
 * 测试 D: 多次 post/wait
 * ================================================================ */
static int test_sem_multi_post_wait(void)
{
    semaphore_t sem;
    sem_init(&sem, 0, 10);

    /* post 3 次 */
    sem_post(&sem);
    sem_post(&sem);
    sem_post(&sem);
    TEST_ASSERT(sem_get_count(&sem) == 3, "count should be 3 after 3 posts");

    /* wait 3 次 */
    sem_wait(&sem);
    sem_wait(&sem);
    sem_wait(&sem);
    TEST_ASSERT(sem_get_count(&sem) == 0, "count should be 0 after 3 waits");

    return 0;
}

/* ================================================================
 * 测试 E: 动态创建/销毁
 * ================================================================ */
static int test_sem_create_destroy(void)
{
    semaphore_t *sem = sem_create(2, 10);
    TEST_ASSERT(sem != NULL, "sem_create should return non-NULL");

    TEST_ASSERT(sem_get_count(sem) == 2, "initial count should be 2");

    int ret = sem_wait(sem);
    TEST_ASSERT(ret == 0, "wait on created sem should succeed");
    TEST_ASSERT(sem_get_count(sem) == 1, "count should be 1 after wait");

    ret = sem_post(sem);
    TEST_ASSERT(ret == 0, "post on created sem should succeed");
    TEST_ASSERT(sem_get_count(sem) == 2, "count should be 2 after post");

    sem_destroy(sem);
    return 0;
}

/* ================================================================
 * 测试 F: 超时 — 独立等待者线程超时
 *
 * sem_init(0), 创建 waiter 线程 sem_wait_timeout(100) 阻塞等待。
 * idle 忙等 waiter 结果。超时后 waiter 记录结果并退出。
 * ================================================================ */

static semaphore_t g_timeout_sem;
static volatile int g_sem_waiter_result;
static volatile int g_sem_waiter_done;
static volatile umword_t g_sem_waiter_elapsed;

static void sem_timeout_waiter_entry(void *arg)
{
    (void)arg;
    umword_t start = sys_tick_cnt_get();
    int ret = sem_wait_timeout(&g_timeout_sem, 100);
    umword_t end = sys_tick_cnt_get();

    g_sem_waiter_result = ret;
    g_sem_waiter_elapsed = end - start;
    g_sem_waiter_done = 1;
}

static int test_sem_timeout(void)
{
    thread_t *waiter;

    sem_init(&g_timeout_sem, 0, 5);
    g_sem_waiter_done = 0;

    /* waiter (prio 2) 带 100ms 超时尝试 wait，将阻塞 */
    waiter = thread_create_run(1024, 2, sem_timeout_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    /* idle 忙等 waiter 完成 */
    while (!g_sem_waiter_done)
    {
        // sti();
        // __asm__ volatile("wfi" ::: "memory");
        thread_schedule();
    }

    TEST_ASSERT(g_sem_waiter_result == -ETIMEDOUT,
                "sem_wait_timeout should return -ETIMEDOUT");
    TEST_ASSERT(g_sem_waiter_elapsed >= 40,
                "timeout should take at least ~40 ticks");
    TEST_ASSERT(g_sem_waiter_elapsed <= 200,
                "timeout should not take more than ~200 ticks");

    return 0;
}

/* ================================================================
 * 测试 G: 超时后信号量状态验证
 *
 * 超时返回后，计数值不变，信号量仍可用。
 * ================================================================ */

static int test_sem_timeout_state(void)
{
    thread_t *waiter;

    sem_init(&g_timeout_sem, 0, 5);
    g_sem_waiter_done = 0;

    waiter = thread_create_run(1024, 2, sem_timeout_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    while (!g_sem_waiter_done)
    {
        thread_schedule();
    }

    TEST_ASSERT(g_sem_waiter_result == -ETIMEDOUT, "should timeout");
    /* 超时后 count 仍为 0（未被修改） */
    TEST_ASSERT(sem_get_count(&g_timeout_sem) == 0,
                "count should still be 0 after timeout");

    /* post 后信号量可正常使用 */
    sem_post(&g_timeout_sem);
    TEST_ASSERT(sem_get_count(&g_timeout_sem) == 1, "count should be 1 after post");
    int ret = sem_wait(&g_timeout_sem);
    TEST_ASSERT(ret == 0, "wait after post should succeed");

    return 0;
}

/* ================================================================
 * 测试 H: post 唤醒等待者
 *
 * sem_init(0), waiter 线程 sem_wait 永久阻塞,
 * main 线程 sem_post 唤醒 waiter → waiter 继续执行。
 * ================================================================ */

static semaphore_t g_wake_sem;
static volatile int g_wake_waiter_got_resource;
static volatile int g_wake_waiter_done;

static void wake_waiter_entry(void *arg)
{
    (void)arg;
    int ret = sem_wait(&g_wake_sem);
    if (ret == 0)
    {
        g_wake_waiter_got_resource = 1;
    }
    g_wake_waiter_done = 1;
}

static int test_sem_post_wake(void)
{
    thread_t *waiter;

    sem_init(&g_wake_sem, 0, 5);
    g_wake_waiter_got_resource = 0;
    g_wake_waiter_done = 0;

    /* waiter (prio 2) 永久等待 */
    waiter = thread_create_run(1024, 2, wake_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    /* 给一点时间让 waiter 进入阻塞 */
    for (volatile int i = 0; i < 1000; i++)
    {
        thread_schedule();
    }

    /* post 唤醒 waiter */
    int ret = sem_post(&g_wake_sem);
    TEST_ASSERT(ret == 0, "sem_post should succeed");

    /* idle 忙等 waiter 完成 */
    while (!g_wake_waiter_done)
    {
        thread_schedule();
    }

    TEST_ASSERT(g_wake_waiter_got_resource == 1,
                "waiter should have received resource");
    /* waiter 消费了资源，count 应为 0 */
    TEST_ASSERT(sem_get_count(&g_wake_sem) == 0,
                "count should be 0 after waiter consumed resource");

    return 0;
}

/* ================================================================
 * 测试 I: 多线程竞争
 *
 * 3 个同优先级线程竞争同一信号量，各自原子递增计数器。
 * 信号量初始 count=1，每次只允许一个线程操作。
 * 每个线程: wait → counter++ → post → 循环。
 * ================================================================ */

static semaphore_t g_contend_sem;
static volatile int g_contend_counter;

static void sem_contender_entry(void *arg)
{
    (void)arg;
    int i = 1000;

    while (i--)
    {
        sem_wait(&g_contend_sem);
        g_contend_counter++;
        sem_post(&g_contend_sem);
    }
}

static int test_sem_contention(void)
{
    thread_t *t1, *t2, *t3;
    thread_t *threads[3];

    sem_init(&g_contend_sem, 1, 5);
    g_contend_counter = 0;

    t1 = thread_create(1024, 3);
    t2 = thread_create(1024, 3);
    t3 = thread_create(1024, 3);

    TEST_ASSERT(t1 != NULL, "contender 1 creation");
    TEST_ASSERT(t2 != NULL, "contender 2 creation");
    TEST_ASSERT(t3 != NULL, "contender 3 creation");

    thread_knl_ef_set(t1, sem_contender_entry, 0);
    thread_knl_ef_set(t2, sem_contender_entry, 0);
    thread_knl_ef_set(t3, sem_contender_entry, 0);

    threads[0] = t1;
    threads[1] = t2;
    threads[2] = t3;
    batch_run_threads(threads, 3);

    while (g_contend_counter < 3 * 1000)
    {
        thread_schedule();
        // cpu_sleep();
    }

    TEST_ASSERT(g_contend_counter == 3 * 1000,
                "counter should equal 3000 after all contenders run");
    return 0;
}

/* ================================================================
 * 测试 J: 最大计数与溢出检查
 * ================================================================ */

static int test_sem_max_count(void)
{
    semaphore_t sem;
    sem_init(&sem, 2, 5);

    TEST_ASSERT(sem_get_count(&sem) == 2, "initial count should be 2");
    TEST_ASSERT(sem.max_count == 5, "max_count should be 5");

    /* post 到最大值 */
    sem_post(&sem);
    sem_post(&sem);
    sem_post(&sem);
    TEST_ASSERT(sem_get_count(&sem) == 5, "count should be 5 after 3 more posts");

    /* 再次 post 应返回 -EOVERFLOW */
    int ret = sem_post(&sem);
    TEST_ASSERT(ret == -EOVERFLOW, "post beyond max_count should return -EOVERFLOW");
    TEST_ASSERT(sem_get_count(&sem) == 5, "count should remain 5 after overflow post");

    return 0;
}

/* ================================================================
 * 测试 K: sem_destroy 唤醒等待者应返回 -EIDRM
 * ================================================================ */

static semaphore_t g_destroy_sem;
static volatile int g_destroy_waiter_result;
static volatile int g_destroy_waiter_done;

static void destroy_waiter_entry(void *arg)
{
    (void)arg;
    int ret = sem_wait(&g_destroy_sem);
    g_destroy_waiter_result = ret;
    g_destroy_waiter_done = 1;
}

static int test_sem_destroy_wake(void)
{
    thread_t *waiter;

    sem_init(&g_destroy_sem, 0, 5);
    g_destroy_waiter_result = 999;
    g_destroy_waiter_done = 0;

    /* waiter (prio 2) 永久等待 */
    waiter = thread_create_run(1024, 2, destroy_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter thread creation");

    /* 给一点时间让 waiter 进入阻塞 */
    for (volatile int i = 0; i < 1000; i++)
    {
        thread_schedule();
    }

    /* 销毁信号量 — 应唤醒等待者 */
    sem_destroy(&g_destroy_sem);

    /* idle 忙等 waiter 完成 */
    while (!g_destroy_waiter_done)
    {
        thread_schedule();
    }

    TEST_ASSERT(g_destroy_waiter_result == -ECANCELED,
                "waiter woken by destroy should receive -EIDRM");

    return 0;
}

/* ================================================================
 * 测试 L: sem_wait_timeout_ns 纳秒超时
 * ================================================================ */

static volatile int g_sem_ns_done;
static volatile int g_sem_ns_ret;

static void sem_ns_waiter_entry(void *arg)
{
    semaphore_t *sem = (semaphore_t *)arg;
    g_sem_ns_ret = sem_wait_timeout_ns(sem, 5000000);  /* 5ms */
    g_sem_ns_done = 1;
}

static int test_sem_wait_timeout_ns(void)
{
    semaphore_t sem;
    thread_t *waiter;

    sem_init(&sem, 0, 5);
    g_sem_ns_done = 0;
    g_sem_ns_ret  = 0;

    waiter = thread_create_run(1024, 2, sem_ns_waiter_entry, &sem);
    TEST_ASSERT(waiter != NULL, "sem ns waiter thread creation");

    while (!g_sem_ns_done)
    {
        thread_schedule();
    }

    TEST_ASSERT(g_sem_ns_ret == -ETIMEDOUT,
                "sem_wait_timeout_ns should return -ETIMEDOUT on timeout");

    return 0;
}

/* ================================================================
 * 测试 J: 命名信号量
 * ================================================================ */

/**
 * @brief 创建命名信号量，验证基本 wait/post
 */
static int test_sem_named_create(void)
{
    bool_t existed = FALSE;
    semaphore_t *sem = sem_create_named("test_sem", 2, 5, &existed);

    TEST_ASSERT(sem != NULL, "named sem create");
    TEST_ASSERT(existed == FALSE, "newly created should not exist");
    TEST_ASSERT(sem_get_count(sem) == 2, "initial count should be 2");

    /* P 操作 */
    TEST_ASSERT(sem_wait(sem) == 0, "first wait");
    TEST_ASSERT(sem_get_count(sem) == 1, "count after first wait");
    TEST_ASSERT(sem_wait(sem) == 0, "second wait");
    TEST_ASSERT(sem_get_count(sem) == 0, "count after second wait");

    /* V 操作 */
    TEST_ASSERT(sem_post(sem) == 0, "post");
    TEST_ASSERT(sem_get_count(sem) == 1, "count after post");

    /* 清理 */
    sync_name_unregister("test_sem", SEMAPHORE_KOBJ_TYPE);
    sem_destroy(sem);

    return 0;
}

/**
 * @brief 同名创建信号量返回已存在对象
 */
static int test_sem_named_reopen(void)
{
    bool_t existed = FALSE;
    semaphore_t *sem1, *sem2;

    sem1 = sem_create_named("test_sem2", 1, 3, &existed);
    TEST_ASSERT(sem1 != NULL, "first named sem");
    TEST_ASSERT(existed == FALSE, "should be new");

    sem2 = sem_create_named("test_sem2", 99, 99, &existed);
    TEST_ASSERT(sem2 != NULL, "second named sem");
    TEST_ASSERT(existed == TRUE, "should be existing");
    TEST_ASSERT(sem1 == sem2, "same pointer");
    /* 注意：第二次应该返回已存在的信号量，忽略 new count 参数 */
    TEST_ASSERT(sem_get_count(sem1) == 1, "count should be from first creation");
    TEST_ASSERT(sem_get_count(sem2) == 1, "count should be same");

    sync_name_unregister("test_sem2", SEMAPHORE_KOBJ_TYPE);
    sem_destroy(sem1);

    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t semaphore_tests[] = {
    {"basic_post_wait", test_sem_basic},
    {"trywait_fail", test_sem_trywait_fail},
    {"trywait_success", test_sem_trywait_success},
    {"multi_post_wait", test_sem_multi_post_wait},
    {"create_destroy", test_sem_create_destroy},
    {"timeout_basic", test_sem_timeout},
    {"timeout_state", test_sem_timeout_state},
    {"post_wakes_waiter", test_sem_post_wake},
    {"contention", test_sem_contention},
    {"max_count", test_sem_max_count},
    {"destroy_wakes_waiter", test_sem_destroy_wake},
    {"wait_timeout_ns", test_sem_wait_timeout_ns},
    {"named_create", test_sem_named_create},
    {"named_reopen", test_sem_named_reopen},
};

test_suite_t semaphore_test_suite = {
    .name = "semaphore",
    .tests = semaphore_tests,
    .count = ARRARY_LEN(semaphore_tests),
};
