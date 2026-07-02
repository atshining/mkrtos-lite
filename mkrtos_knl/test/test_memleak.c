/**
 * @file test_memleak.c
 * @brief 内核内存泄漏检测测试
 *
 * 测试在各种条件下创建/销毁 task 及其子对象后，
 * 内核堆的空闲内存是否能恢复到测试前水平。
 *
 * 每个测试用例的通用流程：
 *   1. 记录 free_before
 *   2. 创建 task + 附加资源（线程、同步对象等）
 *   3. mk_task_kill 触发异步回收链
 *   4. mk_schedule_timeout 等待 idle 完成所有回收
 *   5. 记录 free_after，断言 free_after == free_before
 *
 * 注意：task 销毁是异步的 — mk_task_kill 只设置 deferred_cb，
 * 实际回收由 idle 线程完成（zombie reap → thread_release →
 * mk_task_release_if_last → mk_task_mark_dead → mk_task_reap_dead →
 * task_release）。
 *
 * @copyright Copyright (c) 2026
 */
#include <test.h>
#include <task.h>
#include <scheduler.h>
#include <wait.h>
#include <kmem.h>
#include <cpulock.h>
#if IS_ENABLED(CONFIG_MUTEX)
#include <mutex.h>
#endif
#if IS_ENABLED(CONFIG_SEMAPHORE)
#include <semaphore.h>
#endif
#if IS_ENABLED(CONFIG_MESSAGE_QUEUE)
#include <message_queue.h>
#endif
#if IS_ENABLED(CONFIG_CONDVAR)
#include <condvar.h>
#endif
#if IS_ENABLED(CONFIG_RWLOCK)
#include <rwlock.h>
#endif
#include <posix_timer.h>

/* rtc.h 中定义，但 posix_timer.h 不直接包含；提供回退定义 */
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 1
#endif
#ifndef CLOCK_REALTIME
#define CLOCK_REALTIME 0
#endif

/* ================================================================
 * 辅助函数
 * ================================================================ */

/**
 * @brief 空入口函数 — 线程被 kill 时通过 deferred_cb 自动退出
 */
static void dummy_thread_entry(void *arg)
{
    (void)arg;
}

/**
 * @brief 创建线程并附加到 task
 *
 * @param task  目标 task
 * @param prio  线程优先级
 * @return 线程指针，失败返回 NULL
 */
static mk_thread_t *create_attached_thread(mk_task_t *task, int prio)
{
    mk_thread_t *th = mk_thread_create(1024, prio);
    if (!th)
        return NULL;
    thread_knl_ef_set(th, dummy_thread_entry, 0);
    mk_task_attach_thread(task, th);
    return th;
}

/**
 * @brief 将线程设为 READY 并加入就绪队列（不立即调度）
 *
 * 必须将线程设为 READY，否则 mk_task_kill 会跳过 IDLE 状态的线程，
 * 导致 task 永远无法进入 dead_task_list 从而泄漏。
 */
static void make_thread_ready(mk_thread_t *th)
{
    mword_t s = mk_cpulock_lock();
    mk_thread_set_state(th, MK_THREAD_READY);
    mk_scheduler_add(&th->sche);
    mk_cpulock_set(s);
}

/**
 * @brief 轮询等待 idle 异步回收所有资源（最多 ~500 ticks）
 *
 * mk_task_kill 只设置 deferred_cb，线程退出后进入 zombie 队列。
 * idle 线程依次回收 zombie → thread_release →
 * mk_task_release_if_last → mk_task_mark_dead。
 * 下一个 idle 周期调用 mk_task_reap_dead → task_release。
 *
 * 固定超时不可靠：系统负载波动时 100 ticks 可能不足以让 idle
 * 完成所有回收工作，导致假阳性。改为轮询等待空闲内存稳定，
 * 每次 yield 10 ticks 给 idle 干活，连续 2 次空闲内存不再
 * 增加即视为回收完成。
 *
 * 最多尝试 50 次（~500 ticks），防止 idle 永久阻塞时测试挂死。
 */
static void wait_for_cleanup(void)
{
    size_t prev, curr;
    int stable = 0;

    /* 先 yield 一次给 idle 机会启动回收 */
    mk_schedule_timeout(10);

    curr = mk_kmem_get_free_size();

    for (int i = 0; i < 50; i++)
    {
        mk_schedule_timeout(10);
        prev = curr;
        curr = mk_kmem_get_free_size();

        if (curr > prev)
        {
            /* 空闲内存在增加，说明 idle 还在回收中，重置计数器 */
            stable = 0;
        }
        else if (curr == prev)
        {
            stable++;
            if (stable >= 2)
                break; /* 连续 2 轮不变，回收完成 */
        }
        else /* curr < prev: 意外消耗，重置计数器 */
        {
            stable = 0;
        }
    }
}

/**
 * @brief 获取内核堆空闲大小并做预检查
 */
static size_t get_free_mem(void)
{
    size_t free_size = mk_kmem_get_free_size();
    TEST_ASSERT(free_size > 0, "kernel heap free size should be > 0");
    return free_size;
}

/**
 * @brief 断言内存无泄漏（free_after == free_before）
 *
 * 失败时打印完整堆块清单，通过 name 字段定位泄漏来源：
 *   "mtx"=mutex, "sem"=sem, "mq."=mq, "cv."=condvar, "rw."=rwlock,
 *   "tmr"=timer, "tsk"=task, "th."=thread, "shm"=shm 等
 */
static int assert_no_leak(size_t free_before, const char *test_name)
{
    size_t free_after = mk_kmem_get_free_size();

    if (free_after != free_before)
    {
        size_t total, free_now;
        mk_printkln("  [LEAK] %s: before=%u after=%u diff=%d",
                    test_name, free_before, free_after,
                    (int)(free_before - free_after));
        mk_printkln("  --- heap blocks dump ---");
        mk_kmem_info(&total, &free_now);
        mk_printkln("  --- end dump (total=%u free=%u) ---", total, free_now);
        return -1;
    }
    return 0;
}

/* ================================================================
 * 测试 1: 创建 task + 线程 → kill → 验证内存恢复
 * ================================================================ */

/**
 * @brief 最基本的泄漏测试：task + 1 线程
 */
static int leak_task_create_kill_test(void)
{
    size_t free_before = get_free_mem();

    mk_task_t *task = mk_task_create();
    TEST_ASSERT(task != NULL, "task create should succeed");

    mk_thread_t *th = create_attached_thread(task, 1);
    TEST_ASSERT(th != NULL, "thread create should succeed");
    make_thread_ready(th);

    mk_task_kill(task);
    wait_for_cleanup();

    return assert_no_leak(free_before, "free memory should match pre-test level (task+1 thread)");
}

/**
 * @brief 空 task（无线程）→ kill → 验证不泄漏
 *
 * 验证 mk_task_kill 对无线程的 task 也能正确标记 dead 并回收。
 * 该场景下没有任何线程触发 deferred cleanup 链，依赖
 * mk_task_kill 内部直接调用 mk_task_mark_dead。
 */
static int leak_task_empty_kill_test(void)
{
    size_t free_before = get_free_mem();

    mk_task_t *task = mk_task_create();
    TEST_ASSERT(task != NULL, "task create should succeed");

    /* 不附加任何线程，直接 kill */
    mk_task_kill(task);
    wait_for_cleanup();

    return assert_no_leak(free_before, "free memory should match after killing empty task");
}

/**
 * @brief task + 多个线程
 */
static int leak_task_with_threads_test(void)
{
    size_t free_before = get_free_mem();

    mk_task_t *task = mk_task_create();
    TEST_ASSERT(task != NULL, "task create should succeed");

    mk_thread_t *th_a = create_attached_thread(task, 1);
    mk_thread_t *th_b = create_attached_thread(task, 1);
    mk_thread_t *th_c = create_attached_thread(task, 1);
    TEST_ASSERT(th_a && th_b && th_c, "all threads should be created");
    make_thread_ready(th_a);
    make_thread_ready(th_b);
    make_thread_ready(th_c);

    mk_task_kill(task);
    wait_for_cleanup();

    return assert_no_leak(free_before, "free memory should match pre-test level (task+3 threads)");
}

/* ================================================================
 * 测试 2: task + mutex → kill → 验证恢复
 * ================================================================ */

#if IS_ENABLED(CONFIG_MUTEX)
/**
 * @brief task + 3 种类型 mutex（NORMAL/RECURSIVE/ERRORCHECK）
 */
static int leak_task_with_mutexes_test(void)
{
    size_t free_before = get_free_mem();

    mk_task_t *task = mk_task_create();
    TEST_ASSERT(task != NULL, "task create");

    mk_thread_t *th = create_attached_thread(task, 1);
    TEST_ASSERT(th != NULL, "thread create");
    make_thread_ready(th);

    /* 创建三种类型 mutex 并绑定到 task */
    mk_mutex_t *mtx_normal = mk_mutex_create();
    mk_mutex_t *mtx_recursive = mk_mutex_create_typed(MK_MUTEX_RECURSIVE);
    mk_mutex_t *mtx_errorcheck = mk_mutex_create_typed(MK_MUTEX_ERRORCHECK);
    TEST_ASSERT(mtx_normal && mtx_recursive && mtx_errorcheck, "mutex create");

    TEST_ASSERT(mk_task_sync_alloc(task, &mtx_normal->kobj) >= 0, "bind mtx_normal");
    TEST_ASSERT(mk_task_sync_alloc(task, &mtx_recursive->kobj) >= 0, "bind mtx_recursive");
    TEST_ASSERT(mk_task_sync_alloc(task, &mtx_errorcheck->kobj) >= 0, "bind mtx_errorcheck");

    mk_task_kill(task);
    wait_for_cleanup();

    return assert_no_leak(free_before, "free memory should match (task+3 mutexes)");
}
#endif /* CONFIG_MUTEX */

/* ================================================================
 * 测试 3: task + semaphore → kill → 验证恢复
 * ================================================================ */

#if IS_ENABLED(CONFIG_SEMAPHORE)
static int leak_task_with_semaphores_test(void)
{
    size_t free_before = get_free_mem();

    mk_task_t *task = mk_task_create();
    TEST_ASSERT(task != NULL, "task create");

    mk_thread_t *th = create_attached_thread(task, 1);
    TEST_ASSERT(th != NULL, "thread create");
    make_thread_ready(th);

    mk_semaphore_t *sem_a = mk_sem_create(0, 10);
    mk_semaphore_t *sem_b = mk_sem_create(5, 5);
    mk_semaphore_t *sem_c = mk_sem_create(1, 1); /* binary sem */
    TEST_ASSERT(sem_a && sem_b && sem_c, "sem create");

    TEST_ASSERT(mk_task_sync_alloc(task, &sem_a->kobj) >= 0, "bind sem_a");
    TEST_ASSERT(mk_task_sync_alloc(task, &sem_b->kobj) >= 0, "bind sem_b");
    TEST_ASSERT(mk_task_sync_alloc(task, &sem_c->kobj) >= 0, "bind sem_c");

    mk_task_kill(task);
    wait_for_cleanup();

    return assert_no_leak(free_before, "free memory should match (task+3 semaphores)");
}
#endif /* CONFIG_SEMAPHORE */

/* ================================================================
 * 测试 4: task + message queue → kill → 验证恢复
 * ================================================================ */

#if IS_ENABLED(CONFIG_MESSAGE_QUEUE)
static int leak_task_with_mq_test(void)
{
    size_t free_before = get_free_mem();

    mk_task_t *task = mk_task_create();
    TEST_ASSERT(task != NULL, "task create");

    mk_thread_t *th = create_attached_thread(task, 1);
    TEST_ASSERT(th != NULL, "thread create");
    make_thread_ready(th);

    /* mq 创建时内部分配环形缓冲区 */
    mk_message_queue_t *mq_a = mk_mq_create(10, 32);  /* 10 slots × 32 bytes */
    mk_message_queue_t *mq_b = mk_mq_create(4, 256);  /* 4 slots × 256 bytes */
    TEST_ASSERT(mq_a && mq_b, "mq create");

    TEST_ASSERT(mk_task_sync_alloc(task, &mq_a->kobj) >= 0, "bind mq_a");
    TEST_ASSERT(mk_task_sync_alloc(task, &mq_b->kobj) >= 0, "bind mq_b");

    mk_task_kill(task);
    wait_for_cleanup();

    return assert_no_leak(free_before, "free memory should match (task+2 mq)");
}
#endif /* CONFIG_MESSAGE_QUEUE */

/* ================================================================
 * 测试 5: task + condvar → kill → 验证恢复
 * ================================================================ */

#if IS_ENABLED(CONFIG_CONDVAR)
static int leak_task_with_condvar_test(void)
{
    size_t free_before = get_free_mem();

    mk_task_t *task = mk_task_create();
    TEST_ASSERT(task != NULL, "task create");

    mk_thread_t *th = create_attached_thread(task, 1);
    TEST_ASSERT(th != NULL, "thread create");
    make_thread_ready(th);

    mk_condvar_t *cv_a = mk_condvar_create();
    mk_condvar_t *cv_b = mk_condvar_create();
    TEST_ASSERT(cv_a && cv_b, "condvar create");

    TEST_ASSERT(mk_task_sync_alloc(task, &cv_a->kobj) >= 0, "bind cv_a");
    TEST_ASSERT(mk_task_sync_alloc(task, &cv_b->kobj) >= 0, "bind cv_b");

    mk_task_kill(task);
    wait_for_cleanup();

    return assert_no_leak(free_before, "free memory should match (task+2 condvar)");
}
#endif /* CONFIG_CONDVAR */

/* ================================================================
 * 测试 6: task + rwlock → kill → 验证恢复
 * ================================================================ */

#if IS_ENABLED(CONFIG_RWLOCK)
static int leak_task_with_rwlock_test(void)
{
    size_t free_before = get_free_mem();

    mk_task_t *task = mk_task_create();
    TEST_ASSERT(task != NULL, "task create");

    mk_thread_t *th = create_attached_thread(task, 1);
    TEST_ASSERT(th != NULL, "thread create");
    make_thread_ready(th);

    mk_rwlock_t *rw_a = mk_rwlock_create();
    mk_rwlock_t *rw_b = mk_rwlock_create();
    TEST_ASSERT(rw_a && rw_b, "rwlock create");

    TEST_ASSERT(mk_task_sync_alloc(task, &rw_a->kobj) >= 0, "bind rw_a");
    TEST_ASSERT(mk_task_sync_alloc(task, &rw_b->kobj) >= 0, "bind rw_b");

    mk_task_kill(task);
    wait_for_cleanup();

    return assert_no_leak(free_before, "free memory should match (task+2 rwlock)");
}
#endif /* CONFIG_RWLOCK */

/* ================================================================
 * 测试 7: task + 混合同步对象 → kill → 验证恢复
 * ================================================================ */

static int leak_task_with_mixed_sync_test(void)
{
    size_t free_before = get_free_mem();

    mk_task_t *task = mk_task_create();
    TEST_ASSERT(task != NULL, "task create");

    mk_thread_t *th = create_attached_thread(task, 1);
    TEST_ASSERT(th != NULL, "thread create");
    make_thread_ready(th);

    /* 每种类型的同步对象各创建一个，模拟真实应用场景 */

#if IS_ENABLED(CONFIG_MUTEX)
    mk_mutex_t *mtx = mk_mutex_create();
    TEST_ASSERT(mtx != NULL, "mutex create");
    TEST_ASSERT(mk_task_sync_alloc(task, &mtx->kobj) >= 0, "bind mutex");
#endif

#if IS_ENABLED(CONFIG_SEMAPHORE)
    mk_semaphore_t *sem = mk_sem_create(0, 5);
    TEST_ASSERT(sem != NULL, "sem create");
    TEST_ASSERT(mk_task_sync_alloc(task, &sem->kobj) >= 0, "bind sem");
#endif

#if IS_ENABLED(CONFIG_MESSAGE_QUEUE)
    mk_message_queue_t *mq = mk_mq_create(4, 64);
    TEST_ASSERT(mq != NULL, "mq create");
    TEST_ASSERT(mk_task_sync_alloc(task, &mq->kobj) >= 0, "bind mq");
#endif

#if IS_ENABLED(CONFIG_CONDVAR)
    mk_condvar_t *cv = mk_condvar_create();
    TEST_ASSERT(cv != NULL, "condvar create");
    TEST_ASSERT(mk_task_sync_alloc(task, &cv->kobj) >= 0, "bind condvar");
#endif

#if IS_ENABLED(CONFIG_RWLOCK)
    mk_rwlock_t *rw = mk_rwlock_create();
    TEST_ASSERT(rw != NULL, "rwlock create");
    TEST_ASSERT(mk_task_sync_alloc(task, &rw->kobj) >= 0, "bind rwlock");
#endif

    mk_task_kill(task);
    wait_for_cleanup();

    return assert_no_leak(free_before, "free memory should match (task+mixed sync objects)");
}

/* ================================================================
 * 测试 8: task + POSIX timer → kill → 验证恢复
 * ================================================================ */

static int leak_task_with_posix_timer_test(void)
{
    size_t free_before = get_free_mem();

    mk_task_t *task = mk_task_create();
    TEST_ASSERT(task != NULL, "task create");

    mk_thread_t *th = create_attached_thread(task, 1);
    TEST_ASSERT(th != NULL, "thread create");
    make_thread_ready(th);

    mk_posix_timer_t *pt_a = mk_posix_timer_create(CLOCK_MONOTONIC);
    mk_posix_timer_t *pt_b = mk_posix_timer_create(CLOCK_MONOTONIC);
    TEST_ASSERT(pt_a && pt_b, "posix timer create");

    TEST_ASSERT(mk_task_sync_alloc(task, &pt_a->kobj) >= 0, "bind pt_a");
    TEST_ASSERT(mk_task_sync_alloc(task, &pt_b->kobj) >= 0, "bind pt_b");

    mk_task_kill(task);
    wait_for_cleanup();

    return assert_no_leak(free_before, "free memory should match (task+2 posix timer)");
}

/* ================================================================
 * 测试 9: 压力测试 — 连续创建/销毁，验证无累积泄漏
 * ================================================================ */

/**
 * @brief 连续 10 次创建并销毁 task（含线程+同步对象），验证无累积泄漏
 *
 * 如果存在累积泄漏，每次迭代后 free 会逐渐减少，最后一次断言会失败。
 */
static int leak_task_stress_test(void)
{
#define STRESS_ITERATIONS 10
    size_t free_before = get_free_mem();

    for (int i = 0; i < STRESS_ITERATIONS; i++)
    {
        mk_task_t *task = mk_task_create();
        TEST_ASSERT(task != NULL, "stress: task create");

        mk_thread_t *th = create_attached_thread(task, 1);
        TEST_ASSERT(th != NULL, "stress: thread create");
        make_thread_ready(th);

#if IS_ENABLED(CONFIG_MUTEX)
        {
            mk_mutex_t *mtx = mk_mutex_create();
            TEST_ASSERT(mtx != NULL, "stress: mutex create");
            mk_task_sync_alloc(task, &mtx->kobj);
        }
#endif
#if IS_ENABLED(CONFIG_SEMAPHORE)
        {
            mk_semaphore_t *sem = mk_sem_create(0, 1);
            TEST_ASSERT(sem != NULL, "stress: sem create");
            mk_task_sync_alloc(task, &sem->kobj);
        }
#endif

        mk_task_kill(task);
        wait_for_cleanup();
    }

    return assert_no_leak(free_before, "free memory should match after 10 create/kill cycles");
#undef STRESS_ITERATIONS
}

/* ================================================================
 * 测试套件定义
 * ================================================================ */

static test_case_t memleak_tests[] = {
    {"leak_task_create_kill",    leak_task_create_kill_test},
    {"leak_task_empty_kill",     leak_task_empty_kill_test},
    {"leak_task_with_threads",   leak_task_with_threads_test},
#if IS_ENABLED(CONFIG_MUTEX)
    {"leak_task_with_mutexes",   leak_task_with_mutexes_test},
#endif
#if IS_ENABLED(CONFIG_SEMAPHORE)
    {"leak_task_with_semaphores", leak_task_with_semaphores_test},
#endif
#if IS_ENABLED(CONFIG_MESSAGE_QUEUE)
    {"leak_task_with_mq",        leak_task_with_mq_test},
#endif
#if IS_ENABLED(CONFIG_CONDVAR)
    {"leak_task_with_condvar",   leak_task_with_condvar_test},
#endif
#if IS_ENABLED(CONFIG_RWLOCK)
    {"leak_task_with_rwlock",    leak_task_with_rwlock_test},
#endif
    {"leak_task_with_mixed_sync", leak_task_with_mixed_sync_test},
    {"leak_task_with_posix_timer", leak_task_with_posix_timer_test},
    {"leak_task_stress",         leak_task_stress_test},
};

test_suite_t memleak_test_suite = {
    .name  = "memleak",
    .tests = memleak_tests,
    .count = ARRARY_LEN(memleak_tests),
};
