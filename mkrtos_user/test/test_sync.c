/**
 * @file test_sync.c
 * @brief 用户态同步对象系统调用测试
 *
 * 测试 mutex 和 semaphore 的创建、操作、销毁全生命周期，
 * 覆盖正常路径、错误路径、边界条件和 handle 耗尽场景。
 */

#include "test_fw.h"
#include <sync.h>

/* ================================================================
 * Mutex 测试
 * ================================================================ */

/**
 * @brief 基本创建/销毁生命周期
 */
static int test_mutex_create_destroy(void)
{
    int mtx = mutex_create();
    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    return 0;
}

/**
 * @brief 加锁/解锁成功路径
 */
static int test_mutex_lock_unlock(void)
{
    int mtx = mutex_create();
    TEST_ASSERT_OK(mtx, "mutex_create");

    TEST_ASSERT_EQ(mutex_lock(mtx, 0), 0, "mutex_lock");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex_unlock");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    return 0;
}

/**
 * @brief trylock 空闲 mutex 应成功
 */
static int test_mutex_trylock_free(void)
{
    int mtx = mutex_create();
    TEST_ASSERT_OK(mtx, "mutex_create");

    TEST_ASSERT_EQ(mutex_trylock(mtx), 0, "mutex_trylock");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex_unlock");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    return 0;
}

/**
 * @brief trylock 已持有的 mutex 应返回 EBUSY
 */
static int test_mutex_trylock_busy(void)
{
    int mtx = mutex_create();
    TEST_ASSERT_OK(mtx, "mutex_create");

    TEST_ASSERT_EQ(mutex_lock(mtx, 0), 0, "mutex_lock (first)");
    TEST_ASSERT_ERRNO(mutex_trylock(mtx), EBUSY, "mutex_trylock on held");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex_unlock");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    return 0;
}

/**
 * @brief 同线程重复加锁应返回 EDEADLK（非递归锁）
 */
static int test_mutex_deadlock(void)
{
    int mtx = mutex_create();
    TEST_ASSERT_OK(mtx, "mutex_create");

    TEST_ASSERT_EQ(mutex_lock(mtx, 0), 0, "mutex_lock (first)");
    TEST_ASSERT_ERRNO(mutex_lock(mtx, 0), EDEADLK, "mutex_lock (second, same thread)");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex_unlock");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    return 0;
}

/**
 * @brief 未持有者解锁应返回 EPERM
 */
static int test_mutex_unlock_not_owner(void)
{
    int mtx = mutex_create();
    TEST_ASSERT_OK(mtx, "mutex_create");

    /* 未加锁直接解锁 */
    TEST_ASSERT_ERRNO(mutex_unlock(mtx), EPERM, "mutex_unlock without lock");

    /* 加锁后由"另一个上下文"解锁 — 单线程中无法测试，
     * 但确保加锁再解锁后，再解锁返回 EPERM */
    TEST_ASSERT_EQ(mutex_lock(mtx, 0), 0, "mutex_lock");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex_unlock");
    TEST_ASSERT_ERRNO(mutex_unlock(mtx), EPERM, "mutex_unlock after already unlocked");

    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    return 0;
}

/**
 * @brief 无效 handle 操作应返回 EINVAL
 */
static int test_mutex_bad_handle(void)
{
    int bad_handles[] = { -1, 999, 16, 100 };

    for (int i = 0; i < 4; i++)
    {
        int h = bad_handles[i];
        TEST_ASSERT_ERRNO(mutex_lock(h, 0), EINVAL, "mutex_lock bad handle");
        TEST_ASSERT_ERRNO(mutex_trylock(h), EINVAL, "mutex_trylock bad handle");
        TEST_ASSERT_ERRNO(mutex_unlock(h), EINVAL, "mutex_unlock bad handle");
        TEST_ASSERT_ERRNO(mutex_destroy(h), EINVAL, "mutex_destroy bad handle");
    }

    return 0;
}

/**
 * @brief 重复销毁返回 EINVAL
 */
static int test_mutex_double_destroy(void)
{
    int mtx = mutex_create();
    TEST_ASSERT_OK(mtx, "mutex_create");

    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy (first)");
    TEST_ASSERT_ERRNO(mutex_destroy(mtx), EINVAL, "mutex_destroy (second)");
    return 0;
}

/**
 * @brief 创建 16 个 mutex 后第 17 个应失败
 */
static int test_mutex_handle_exhaustion(void)
{
    int handles[17];
    int i;

    /* 创建 16 个，填满 handle 表 */
    for (i = 0; i < 16; i++)
    {
        handles[i] = mutex_create();
        TEST_ASSERT_OK(handles[i], "mutex_create in loop");
    }

    /* 第 17 个应失败 */
    TEST_ASSERT_ERRNO(mutex_create(), ENOMEM, "17th mutex_create");

    /* 销毁所有 */
    for (i = 0; i < 16; i++)
    {
        TEST_ASSERT_EQ(mutex_destroy(handles[i]), 0, "mutex_destroy in loop");
    }

    return 0;
}

/* ================================================================
 * Semaphore 测试
 * ================================================================ */

/**
 * @brief 基本创建/销毁生命周期
 */
static int test_sem_create_destroy(void)
{
    int sem = sem_create(0, 5);
    TEST_ASSERT_OK(sem, "sem_create");
    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief sem(0,1): post 后 wait 成功
 */
static int test_sem_wait_post(void)
{
    int sem = sem_create(0, 1);
    TEST_ASSERT_OK(sem, "sem_create");

    TEST_ASSERT_EQ(sem_post(sem), 0, "sem_post");
    TEST_ASSERT_EQ(sem_wait(sem, 0), 0, "sem_wait");
    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief sem(0,1): trywait 应返回 EAGAIN
 */
static int test_sem_trywait_empty(void)
{
    int sem = sem_create(0, 1);
    TEST_ASSERT_OK(sem, "sem_create");

    TEST_ASSERT_ERRNO(sem_trywait(sem), EAGAIN, "sem_trywait on empty");
    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief sem(0,1): post 两次，第二次返回 EOVERFLOW
 */
static int test_sem_overflow(void)
{
    int sem = sem_create(0, 1);
    TEST_ASSERT_OK(sem, "sem_create");

    TEST_ASSERT_EQ(sem_post(sem), 0, "sem_post (first)");
    TEST_ASSERT_ERRNO(sem_post(sem), EOVERFLOW, "sem_post (second, overflow)");

    /* wait 消费掉后可以再 post */
    TEST_ASSERT_EQ(sem_wait(sem, 0), 0, "sem_wait");
    TEST_ASSERT_EQ(sem_post(sem), 0, "sem_post (after wait)");

    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief sem(0,5): 先 post 3 次，再 wait 3 次
 */
static int test_sem_post_before_wait(void)
{
    int sem = sem_create(0, 5);
    TEST_ASSERT_OK(sem, "sem_create");

    /* post 3 次 */
    for (int i = 0; i < 3; i++)
    {
        TEST_ASSERT_EQ(sem_post(sem), 0, "sem_post");
    }

    /* wait 3 次 */
    for (int i = 0; i < 3; i++)
    {
        TEST_ASSERT_EQ(sem_wait(sem, 0), 0, "sem_wait");
    }

    /* 此时 count 应为 0 */
    TEST_ASSERT_ERRNO(sem_trywait(sem), EAGAIN, "sem_trywait after all consumed");

    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief 无效 handle 操作应返回 EINVAL
 */
static int test_sem_bad_handle(void)
{
    int bad_handles[] = { -1, 999, 16, 100 };

    for (int i = 0; i < 4; i++)
    {
        int h = bad_handles[i];
        TEST_ASSERT_ERRNO(sem_wait(h, 0), EINVAL, "sem_wait bad handle");
        TEST_ASSERT_ERRNO(sem_trywait(h), EINVAL, "sem_trywait bad handle");
        TEST_ASSERT_ERRNO(sem_post(h), EINVAL, "sem_post bad handle");
        TEST_ASSERT_ERRNO(sem_destroy(h), EINVAL, "sem_destroy bad handle");
        TEST_ASSERT_ERRNO(sem_get_count(h), EINVAL, "sem_get_count bad handle");
    }

    return 0;
}

/**
 * @brief 创建 16 个 semaphore 后第 17 个应失败
 */
static int test_sem_handle_exhaustion(void)
{
    int handles[17];
    int i;

    /* 创建 16 个，填满 handle 表 */
    for (i = 0; i < 16; i++)
    {
        handles[i] = sem_create(0, 10);
        TEST_ASSERT_OK(handles[i], "sem_create in loop");
    }

    /* 第 17 个应失败 */
    TEST_ASSERT_ERRNO(sem_create(0, 1), ENOMEM, "17th sem_create");

    /* 销毁所有 */
    for (i = 0; i < 16; i++)
    {
        TEST_ASSERT_EQ(sem_destroy(handles[i]), 0, "sem_destroy in loop");
    }

    return 0;
}

/**
 * @brief sem 带超时的 wait：count=0 且 timeout=1ms → ETIMEDOUT
 */
static int test_sem_wait_timeout(void)
{
    int sem = sem_create(0, 1);
    TEST_ASSERT_OK(sem, "sem_create");

    /* count=0，1ms 超时，应返回 ETIMEDOUT */
    TEST_ASSERT_ERRNO(sem_wait(sem, 1), ETIMEDOUT, "sem_wait timeout 1ms");

    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief sem_get_count 查询计数值
 */
static int test_sem_get_count(void)
{
    int sem = sem_create(0, 5);
    TEST_ASSERT_OK(sem, "sem_create");

    /* 初始 count = 0 */
    TEST_ASSERT_EQ(sem_get_count(sem), 0, "sem_get_count initial");

    /* post 后 count = 1 */
    TEST_ASSERT_EQ(sem_post(sem), 0, "sem_post");
    TEST_ASSERT_EQ(sem_get_count(sem), 1, "sem_get_count after post");

    /* post 多次 */
    TEST_ASSERT_EQ(sem_post(sem), 0, "sem_post");
    TEST_ASSERT_EQ(sem_post(sem), 0, "sem_post");
    TEST_ASSERT_EQ(sem_get_count(sem), 3, "sem_get_count after 3 posts");

    /* wait 后递减 */
    TEST_ASSERT_EQ(sem_wait(sem, 0), 0, "sem_wait");
    TEST_ASSERT_EQ(sem_get_count(sem), 2, "sem_get_count after 1 wait");

    /* 消费完 */
    TEST_ASSERT_EQ(sem_wait(sem, 0), 0, "sem_wait");
    TEST_ASSERT_EQ(sem_wait(sem, 0), 0, "sem_wait");
    TEST_ASSERT_EQ(sem_get_count(sem), 0, "sem_get_count all consumed");

    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief mutex 纳秒超时：自死锁 → EDEADLK（比超时优先）
 */
static int test_mutex_lock_ns_timeout(void)
{
    int mtx = mutex_create();
    TEST_ASSERT_OK(mtx, "mutex_create");

    /* 先锁一次 */
    TEST_ASSERT_EQ(mutex_lock(mtx, 0), 0, "mutex_lock (first)");

    /* 同线程再加锁，带 100ms (100_000_000ns) 超时 → 死锁检测优先返回 EDEADLK */
    TEST_ASSERT_ERRNO(mutex_lock_ns(mtx, 100000000ULL), EDEADLK,
                      "mutex_lock_ns deadlock");

    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex_unlock");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    return 0;
}

/**
 * @brief semaphore 纳秒超时：count=0 + 1ms → ETIMEDOUT
 */
static int test_sem_wait_ns_timeout(void)
{
    int sem = sem_create(0, 1);
    TEST_ASSERT_OK(sem, "sem_create");

    /* count=0, 1ms (1_000_000ns) 超时 → ETIMEDOUT */
    TEST_ASSERT_ERRNO(sem_wait_ns(sem, 1000000ULL), ETIMEDOUT,
                      "sem_wait_ns timeout 1ms");

    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/* ================================================================
 * 测试用例和套件
 * ================================================================ */

static const test_case_t sync_tests[] = {
    /* Mutex */
    TEST_CASE(test_mutex_create_destroy),
    TEST_CASE(test_mutex_lock_unlock),
    TEST_CASE(test_mutex_trylock_free),
    TEST_CASE(test_mutex_trylock_busy),
    TEST_CASE(test_mutex_deadlock),
    TEST_CASE(test_mutex_unlock_not_owner),
    TEST_CASE(test_mutex_bad_handle),
    TEST_CASE(test_mutex_double_destroy),
    TEST_CASE(test_mutex_handle_exhaustion),
    /* Semaphore */
    TEST_CASE(test_sem_create_destroy),
    TEST_CASE(test_sem_wait_post),
    TEST_CASE(test_sem_trywait_empty),
    TEST_CASE(test_sem_overflow),
    TEST_CASE(test_sem_post_before_wait),
    TEST_CASE(test_sem_bad_handle),
    TEST_CASE(test_sem_handle_exhaustion),
    TEST_CASE(test_sem_wait_timeout),
    TEST_CASE(test_sem_get_count),
    TEST_CASE(test_mutex_lock_ns_timeout),
    TEST_CASE(test_sem_wait_ns_timeout),
};

const test_suite_t g_suite_sync = {
    .name = "sync",
    .tests = sync_tests,
    .count = sizeof(sync_tests) / sizeof(sync_tests[0]),
};
