/**
 * @file test_rwlock.c
 * @author ATShining (1358745329@qq.com)
 * @brief 读写锁测试套件 — 单线程语义验证
 * @version 0.1
 * @date 2026-06-27
 *
 * @copyright Copyright (c) 2026
 *
 * 所有测试均为单线程，覆盖：创建/销毁、读锁/写锁、trylock、
 * 超时、死锁检测、命名对象、状态查询、ISR 安全解锁。
 * 跨线程并发/互斥测试见文件末尾 #if CONFIG_RWLOCK_TEST_MULTITHREAD 块。
 */
#ifndef CONFIG_RWLOCK_TEST_MULTITHREAD
#define CONFIG_RWLOCK_TEST_MULTITHREAD 0
#endif
#include <test.h>
#include <rwlock.h>
#include <semaphore.h>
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

static int test_rwlock_create_destroy(void)
{
    rwlock_t *rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create should return non-NULL");
    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 测试 B: 读锁基本操作
 * ================================================================ */

static int test_rwlock_read_lock_unlock(void)
{
    rwlock_t *rw;
    int ret;

    rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create");

    ret = rwlock_read_lock(rw);
    TEST_ASSERT(ret == 0, "read_lock should succeed");
    TEST_ASSERT(rw->readers == 1, "readers should be 1");

    ret = rwlock_read_unlock(rw);
    TEST_ASSERT(ret == 0, "read_unlock should succeed");
    TEST_ASSERT(rw->readers == 0, "readers should be 0");

    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 测试 C: 写锁基本操作
 * ================================================================ */

static int test_rwlock_write_lock_unlock(void)
{
    rwlock_t *rw;
    thread_t *cur = thread_get_current();
    int ret;

    rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create");

    ret = rwlock_write_lock(rw);
    TEST_ASSERT(ret == 0, "write_lock should succeed");
    TEST_ASSERT(rw->writing == TRUE, "writing should be TRUE");
    TEST_ASSERT(rw->writer == cur, "writer should be current thread");

    ret = rwlock_write_unlock(rw);
    TEST_ASSERT(ret == 0, "write_unlock should succeed");
    TEST_ASSERT(rw->writing == FALSE, "writing should be FALSE");
    TEST_ASSERT(rw->writer == NULL, "writer should be NULL");

    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 测试 D: 递归读锁
 * ================================================================ */

static int test_rwlock_nested_read(void)
{
    rwlock_t *rw;
    int ret;

    rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create");

    /* 三次嵌套读锁 */
    ret = rwlock_read_lock(rw);
    TEST_ASSERT(ret == 0, "nested read #1");
    TEST_ASSERT(rw->readers == 1, "readers after first lock");
    ret = rwlock_read_lock(rw);
    TEST_ASSERT(ret == 0, "nested read #2");
    TEST_ASSERT(rw->readers == 2, "readers after second lock");
    ret = rwlock_read_lock(rw);
    TEST_ASSERT(ret == 0, "nested read #3");
    TEST_ASSERT(rw->readers == 3, "readers after third lock");

    /* 三次解锁 */
    rwlock_read_unlock(rw);
    TEST_ASSERT(rw->readers == 2, "readers after first unlock");
    rwlock_read_unlock(rw);
    TEST_ASSERT(rw->readers == 1, "readers after second unlock");
    rwlock_read_unlock(rw);
    TEST_ASSERT(rw->readers == 0, "readers after third unlock");

    /* 全部释放后应能获取写锁 */
    ret = rwlock_write_trylock(rw);
    TEST_ASSERT(ret == 0, "write_trylock after all reads released");

    rwlock_write_unlock(rw);
    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 测试 E: trylock
 * ================================================================ */

static int test_rwlock_read_trylock(void)
{
    rwlock_t *rw;
    int ret;

    rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create");

    /* 空闲时成功 */
    ret = rwlock_read_trylock(rw);
    TEST_ASSERT(ret == 0, "read_trylock on free rwlock should succeed");
    rwlock_read_unlock(rw);

    /* 递归读锁 */
    rwlock_read_lock(rw);
    ret = rwlock_read_trylock(rw);
    TEST_ASSERT(ret == 0, "read_trylock while read-locked (multi-reader)");
    rwlock_read_unlock(rw);
    rwlock_read_unlock(rw);

    /* 写者自我读锁 → 死锁 */
    rwlock_write_lock(rw);
    ret = rwlock_read_trylock(rw);
    TEST_ASSERT(ret == -EDEADLK, "read_trylock self write-held → EDEADLK");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

static int test_rwlock_write_trylock(void)
{
    rwlock_t *rw;
    int ret;

    rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create");

    /* 空闲时成功 */
    ret = rwlock_write_trylock(rw);
    TEST_ASSERT(ret == 0, "write_trylock on free rwlock should succeed");
    rwlock_write_unlock(rw);

    /* 读者持有 → 失败 */
    rwlock_read_lock(rw);
    ret = rwlock_write_trylock(rw);
    TEST_ASSERT(ret == -EBUSY, "write_trylock while read-locked → EBUSY");
    rwlock_read_unlock(rw);

    /* 重复写锁 → 死锁 */
    rwlock_write_lock(rw);
    ret = rwlock_write_trylock(rw);
    TEST_ASSERT(ret == -EDEADLK, "write_trylock self write-held → EDEADLK");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 测试 F: 超时
 * ================================================================ */

static int test_rwlock_read_timeout(void)
{
    rwlock_t *rw;
    int ret;

    rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create");

    /* 空闲时成功 */
    ret = rwlock_read_lock_timeout(rw, 100);
    TEST_ASSERT(ret == 0, "read_lock_timeout free should succeed");
    rwlock_read_unlock(rw);

    /* 递归读锁 */
    rwlock_read_lock(rw);
    ret = rwlock_read_lock_timeout(rw, 0);
    TEST_ASSERT(ret == 0, "read_lock_timeout ns=0 while read-locked (multi-reader)");
    rwlock_read_unlock(rw);
    rwlock_read_unlock(rw);

    /* 写者自我读锁 → EDEADLK */
    rwlock_write_lock(rw);
    ret = rwlock_read_lock_timeout(rw, 100);
    TEST_ASSERT(ret == -EDEADLK, "read_lock_timeout self write-held → EDEADLK");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

static int test_rwlock_write_timeout(void)
{
    rwlock_t *rw;
    int ret;

    rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create");

    /* 空闲时成功 */
    ret = rwlock_write_lock_timeout(rw, 100);
    TEST_ASSERT(ret == 0, "write_lock_timeout free should succeed");
    rwlock_write_unlock(rw);

    /* 读者持有 → 超时 */
    rwlock_read_lock(rw);
    ret = rwlock_write_lock_timeout(rw, 100);
    TEST_ASSERT(ret == -ETIMEDOUT, "write_lock_timeout while read-locked → ETIMEDOUT");
    rwlock_read_unlock(rw);

    /* 重复写锁 → 死锁 */
    rwlock_write_lock(rw);
    ret = rwlock_write_lock_timeout(rw, 100);
    TEST_ASSERT(ret == -EDEADLK, "write_lock_timeout self write-held → EDEADLK");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 测试 G: 死锁检测
 * ================================================================ */

static int test_rwlock_deadlock_write_read(void)
{
    rwlock_t *rw;
    int ret;

    rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create");

    rwlock_write_lock(rw);
    ret = rwlock_read_lock(rw);
    TEST_ASSERT(ret == -EDEADLK, "writer→reader downgrade → EDEADLK");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

static int test_rwlock_deadlock_write_write(void)
{
    rwlock_t *rw;
    int ret;

    rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create");

    rwlock_write_lock(rw);
    ret = rwlock_write_trylock(rw);
    TEST_ASSERT(ret == -EDEADLK, "writer→writer re-lock → EDEADLK");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 测试 H: 命名创建/打开
 * ================================================================ */

static int test_rwlock_named_create_open(void)
{
    rwlock_t *rw, *rw2;
    bool_t existed = FALSE;

    rw = rwlock_create_named("rw_test1", &existed);
    TEST_ASSERT(rw != NULL, "named create should succeed");
    TEST_ASSERT(existed == FALSE, "should be newly created");

    rw2 = rwlock_create_named("rw_test1", &existed);
    TEST_ASSERT(rw2 != NULL, "second named create should succeed");
    TEST_ASSERT(existed == TRUE, "should indicate already existed");
    TEST_ASSERT(rw == rw2, "should return same object");

    /* 清理 */
    sync_name_unregister_for_kobj(&rw->kobj);
    kobject_list_remove(&rw->kobj);
    return 0;
}

/* ================================================================
 * 测试 I: ISR 安全解锁
 * ================================================================ */

static int test_rwlock_unlock_from_isr(void)
{
    rwlock_t *rw;

    rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create");

    /* 读锁 + ISR 安全解锁 */
    rwlock_read_lock(rw);
    rwlock_read_unlock_from_isr(rw);

    /* 写锁 + ISR 安全解锁 */
    rwlock_write_lock(rw);
    rwlock_write_unlock_from_isr(rw);

    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 测试 J: 状态查询
 * ================================================================ */

static int test_rwlock_get_count(void)
{
    rwlock_t *rw;
    int readers;
    bool_t writing;
    thread_t *w;
    int ret;

    rw = rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock_create");

    /* 空闲状态 */
    ret = rwlock_get_count(rw, &readers, &writing, NULL);
    TEST_ASSERT(ret == 0, "get_count free");
    TEST_ASSERT(readers == 0, "readers=0 when free");
    TEST_ASSERT(writing == FALSE, "writing=FALSE when free");

    /* 读锁状态 */
    rwlock_read_lock(rw);
    ret = rwlock_get_count(rw, &readers, &writing, NULL);
    TEST_ASSERT(ret == 0, "get_count read-locked");
    TEST_ASSERT(readers == 1, "readers=1");
    TEST_ASSERT(writing == FALSE, "writing=FALSE");

    /* 嵌套读锁 */
    rwlock_read_lock(rw);
    ret = rwlock_get_count(rw, &readers, NULL, NULL);
    TEST_ASSERT(ret == 0, "get_count double-read-locked");
    TEST_ASSERT(readers == 2, "readers=2");
    rwlock_read_unlock(rw);
    rwlock_read_unlock(rw);

    /* 写锁状态 */
    rwlock_write_lock(rw);
    ret = rwlock_get_count(rw, &readers, &writing, &w);
    TEST_ASSERT(ret == 0, "get_count write-locked");
    TEST_ASSERT(readers == 0, "readers=0");
    TEST_ASSERT(writing == TRUE, "writing=TRUE");
    TEST_ASSERT(w == thread_get_current(), "writer=current thread");
    rwlock_write_unlock(rw);

    /* NULL 参数 */
    ret = rwlock_get_count(rw, NULL, NULL, NULL);
    TEST_ASSERT(ret == 0, "get_count all-NULL should succeed");

    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * [已屏蔽] 跨线程并发测试
 *
 * 以下测试验证跨线程读写互斥、多读者并发、写者优先、
 * 销毁唤醒等待者等场景。它们依赖信号量和多线程协调。
 *
 * 因 RTOS 线程退出路径 (thread_exit_arch) 存在栈溢出 bug，
 * 暂时通过 CONFIG_RWLOCK_TEST_MULTITHREAD 屏蔽。设置为 1 即可启用。
 * 测试条目加入 rwlock_tests[] 数组即可启用。
 * ================================================================ */
#if CONFIG_RWLOCK_TEST_MULTITHREAD

/* ---- 跨线程测试用的静态变量 ---- */

static rwlock_t g_rw_multi;
static semaphore_t g_rw_multi_sem;
static volatile int g_multi_readers_entered;

static rwlock_t g_rw_write_excl;
static volatile int g_shared_counter;
static volatile int g_writer_done;
static volatile int g_writer2_error;

static rwlock_t g_rw_rw_excl;
static volatile int g_reader_entered_during_write;

static rwlock_t g_rw_writer_prio;
static volatile int g_wprio_order;

static rwlock_t g_rw_destroy_wake;
static volatile int g_destroy_wake_ret;

static rwlock_t g_rw_readers_to_writer;
static semaphore_t g_rw2w_sem;
static semaphore_t g_rw2w_done;
static volatile int g_rw_phase;

static rwlock_t g_rw_isr;
static volatile int g_isr_unlock_ok;

/* ---- 测试 K: 多读者并发 ---- */

static void multi_reader_entry(void *arg)
{
    (void)arg;
    rwlock_read_lock(&g_rw_multi);
    g_multi_readers_entered++;
    sem_post(&g_rw_multi_sem);
    schedule_timeout(50);
    rwlock_read_unlock(&g_rw_multi);
}

static int test_rwlock_multi_readers(void)
{
    thread_t *r1, *r2, *r3;
    int ret;

    rwlock_init(&g_rw_multi);
    sem_init(&g_rw_multi_sem, 0, 3);
    g_multi_readers_entered = 0;

    r1 = thread_create_run(2048, 2, multi_reader_entry, NULL);
    r2 = thread_create_run(2048, 2, multi_reader_entry, NULL);
    r3 = thread_create_run(2048, 2, multi_reader_entry, NULL);
    TEST_ASSERT(r1 != NULL && r2 != NULL && r3 != NULL, "thread creation");

    for (int i = 0; i < 3; i++)
    {
        ret = sem_wait(&g_rw_multi_sem);
        TEST_ASSERT(ret == 0, "sem_wait for reader entry");
    }
    TEST_ASSERT(g_multi_readers_entered == 3, "all 3 readers should hold read lock");
    return 0;
}

/* ---- 测试 L: 写锁互斥 ---- */

static void writer1_entry(void *arg)
{
    (void)arg;
    rwlock_write_lock(&g_rw_write_excl);
    g_shared_counter = 42;
    schedule_timeout(50);
    rwlock_write_unlock(&g_rw_write_excl);
    g_writer_done = 1;
}

static void writer2_entry(void *arg)
{
    (void)arg;
    rwlock_write_lock(&g_rw_write_excl);
    if (g_shared_counter != 42)
        g_writer2_error = 1;
    g_shared_counter = 84;
    rwlock_write_unlock(&g_rw_write_excl);
}

static int test_rwlock_write_exclusive(void)
{
    thread_t *w1, *w2;

    rwlock_init(&g_rw_write_excl);
    g_shared_counter = 0;
    g_writer_done = 0;
    g_writer2_error = 0;

    w1 = thread_create_run(2048, 2, writer1_entry, NULL);
    TEST_ASSERT(w1 != NULL, "writer1 creation");
    schedule_timeout(10);

    w2 = thread_create_run(2048, 1, writer2_entry, NULL);
    TEST_ASSERT(w2 != NULL, "writer2 creation");

    while (!g_writer_done)
        thread_schedule();
    schedule_timeout(50);

    TEST_ASSERT(g_writer2_error == 0, "writer2 should see writer1's value (42)");
    TEST_ASSERT(g_shared_counter == 84, "counter should be 84");
    return 0;
}

/* ---- 测试 M: 读写互斥（写者阻塞读者） ---- */

static void writer_hold_entry(void *arg)
{
    (void)arg;
    rwlock_write_lock(&g_rw_rw_excl);
    schedule_timeout(100);
    rwlock_write_unlock(&g_rw_rw_excl);
}

static void reader_during_write_entry(void *arg)
{
    (void)arg;
    schedule_timeout(10);
    rwlock_read_lock(&g_rw_rw_excl);
    g_reader_entered_during_write++;
    rwlock_read_unlock(&g_rw_rw_excl);
}

static int test_rwlock_write_blocks_readers(void)
{
    thread_t *writer, *reader;

    rwlock_init(&g_rw_rw_excl);
    g_reader_entered_during_write = 0;

    writer = thread_create_run(2048, 2, writer_hold_entry, NULL);
    TEST_ASSERT(writer != NULL, "writer creation");
    schedule_timeout(30);

    reader = thread_create_run(2048, 1, reader_during_write_entry, NULL);
    TEST_ASSERT(reader != NULL, "reader creation");

    TEST_ASSERT(g_reader_entered_during_write == 0,
                "reader should not enter while writer holds lock");
    schedule_timeout(200);
    TEST_ASSERT(g_reader_entered_during_write == 1,
                "reader should enter after writer released");
    return 0;
}

/* ---- 测试 N: 写者优先 ---- */

static void wprio_reader_entry(void *arg)
{
    (void)arg;
    rwlock_read_lock(&g_rw_writer_prio);
    g_wprio_order++;
    rwlock_read_unlock(&g_rw_writer_prio);
}

static void wprio_writer_entry(void *arg)
{
    (void)arg;
    rwlock_write_lock(&g_rw_writer_prio);
    g_wprio_order++;
    rwlock_write_unlock(&g_rw_writer_prio);
}

static int test_rwlock_writer_priority(void)
{
    thread_t *reader1, *reader2, *writer;

    rwlock_init(&g_rw_writer_prio);
    g_wprio_order = 0;

    reader1 = thread_create_run(2048, 2, wprio_reader_entry, NULL);
    reader2 = thread_create_run(2048, 2, wprio_reader_entry, NULL);
    TEST_ASSERT(reader1 != NULL && reader2 != NULL, "reader creation");
    schedule_timeout(10);

    writer = thread_create_run(2048, 3, wprio_writer_entry, NULL);
    TEST_ASSERT(writer != NULL, "writer creation");
    schedule_timeout(10);

    schedule_timeout(100);
    TEST_ASSERT(g_wprio_order == 3, "all three should have executed");
    return 0;
}

/* ---- 测试 O: 销毁唤醒等待者 ---- */

static void destroy_waiter_entry(void *arg)
{
    (void)arg;
    int ret = rwlock_read_lock(&g_rw_destroy_wake);
    g_destroy_wake_ret = ret;
}

static int test_rwlock_destroy_wakes_waiters(void)
{
    thread_t *waiter;

    rwlock_init(&g_rw_destroy_wake);
    g_destroy_wake_ret = 0;

    rwlock_write_lock(&g_rw_destroy_wake);

    waiter = thread_create_run(2048, 2, destroy_waiter_entry, NULL);
    TEST_ASSERT(waiter != NULL, "waiter creation");
    schedule_timeout(10);

    rwlock_destroy(&g_rw_destroy_wake);
    schedule_timeout(50);

    TEST_ASSERT(g_destroy_wake_ret == -EIDRM,
                "waiter should be woken with -EIDRM");
    return 0;
}

/* ---- 测试 P: 多读者释放后写者被唤醒 ---- */

static void r2w_reader_entry(void *arg)
{
    (void)arg;
    rwlock_read_lock(&g_rw_readers_to_writer);
    g_rw_phase = 1;
    sem_wait(&g_rw2w_sem);
    rwlock_read_unlock(&g_rw_readers_to_writer);
}

static void r2w_writer_entry(void *arg)
{
    (void)arg;
    rwlock_write_lock(&g_rw_readers_to_writer);
    g_rw_phase = 2;
    rwlock_write_unlock(&g_rw_readers_to_writer);
    sem_post(&g_rw2w_done);
}

static int test_rwlock_readers_release_writer_woken(void)
{
    thread_t *r1, *r2, *w;

    rwlock_init(&g_rw_readers_to_writer);
    sem_init(&g_rw2w_sem, 0, 2);
    sem_init(&g_rw2w_done, 0, 1);
    g_rw_phase = 0;

    r1 = thread_create_run(2048, 2, r2w_reader_entry, NULL);
    r2 = thread_create_run(2048, 2, r2w_reader_entry, NULL);
    TEST_ASSERT(r1 != NULL && r2 != NULL, "reader creation");
    while (g_rw_phase < 1)
        thread_schedule();

    w = thread_create_run(2048, 3, r2w_writer_entry, NULL);
    TEST_ASSERT(w != NULL, "writer creation");
    schedule_timeout(10);
    TEST_ASSERT(g_rw_phase == 1, "writer should be blocked");

    sem_post(&g_rw2w_sem);
    sem_post(&g_rw2w_sem);
    sem_wait(&g_rw2w_done);

    TEST_ASSERT(g_rw_phase == 2, "writer should have acquired lock");
    return 0;
}

/* ---- 测试 Q: ISR 安全解锁（线程上下文验证 + 等待者唤醒） ---- */

static void isr_reader_entry(void *arg)
{
    (void)arg;
    rwlock_read_lock(&g_rw_isr);
    schedule_timeout(10);
    rwlock_read_unlock_from_isr(&g_rw_isr);
    g_isr_unlock_ok = 1;
}

static int test_rwlock_unlock_from_isr_wake(void)
{
    thread_t *reader;

    rwlock_init(&g_rw_isr);
    g_isr_unlock_ok = 0;

    rwlock_write_lock(&g_rw_isr);
    reader = thread_create_run(2048, 2, isr_reader_entry, NULL);
    TEST_ASSERT(reader != NULL, "reader creation");
    schedule_timeout(5);

    rwlock_write_unlock_from_isr(&g_rw_isr);
    schedule_timeout(50);

    TEST_ASSERT(g_isr_unlock_ok == 1, "reader should be woken via ISR-safe unlock");
    return 0;
}

#endif /* 跨线程并发测试 */

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t rwlock_tests[] = {
    {"create_destroy",           test_rwlock_create_destroy},
    {"read_lock_unlock",        test_rwlock_read_lock_unlock},
    {"write_lock_unlock",       test_rwlock_write_lock_unlock},
    {"nested_read",             test_rwlock_nested_read},
    {"read_trylock",            test_rwlock_read_trylock},
    {"write_trylock",           test_rwlock_write_trylock},
    {"read_timeout",            test_rwlock_read_timeout},
    {"write_timeout",           test_rwlock_write_timeout},
    {"deadlock_write_read",     test_rwlock_deadlock_write_read},
    {"deadlock_write_write",    test_rwlock_deadlock_write_write},
    {"named_create_open",       test_rwlock_named_create_open},
    {"unlock_from_isr",         test_rwlock_unlock_from_isr},
    {"get_count",               test_rwlock_get_count},
#if CONFIG_RWLOCK_TEST_MULTITHREAD
    /* 以下跨线程测试待 RTOS 线程回收 bug 修复后启用 */
    {"multi_readers",           test_rwlock_multi_readers},
    {"write_exclusive",         test_rwlock_write_exclusive},
    {"write_blocks_readers",    test_rwlock_write_blocks_readers},
    {"writer_priority",         test_rwlock_writer_priority},
    {"destroy_wakes_waiters",   test_rwlock_destroy_wakes_waiters},
    {"readers_release_writer",  test_rwlock_readers_release_writer_woken},
    {"unlock_from_isr_wake",    test_rwlock_unlock_from_isr_wake},
#endif
};

test_suite_t rwlock_test_suite = {
    .name = "rwlock",
    .tests = rwlock_tests,
    .count = ARRARY_LEN(rwlock_tests),
};
