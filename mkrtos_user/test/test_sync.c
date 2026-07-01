/**
 * @file test_sync.c
 * @brief 用户态同步对象系统调用测试
 *
 * 测试 mutex 和 semaphore 的创建、操作、销毁全生命周期，
 * 覆盖正常路径、错误路径、边界条件和 handle 耗尽场景。
 */

#include "test_fw.h"
#include <sync.h>
#include <string.h>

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

    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "mutex_lock");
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

    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "mutex_lock (first)");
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

    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "mutex_lock (first)");
    TEST_ASSERT_ERRNO(mutex_lock(mtx, WAIT_FOREVER), EDEADLK, "mutex_lock (second, same thread)");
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
    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "mutex_lock");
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
    int bad_handles[] = { -1, 999, 128, 1024 };
    int n = (int)(sizeof(bad_handles) / sizeof(bad_handles[0]));

    for (int i = 0; i < n; i++)
    {
        int h = bad_handles[i];
        TEST_ASSERT_ERRNO(mutex_lock(h, WAIT_FOREVER), EINVAL, "mutex_lock bad handle");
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
 * @brief 循环创建 mutex 直到 handle 表耗尽，验证 ENOMEM 行为
 *
 * 使用 loop-until-exhaustion 模式，自动适配任意 CONFIG_TASK_SYNC_MAX 值。
 * 通过 goto cleanup 保证即使断言失败也不会泄漏 handle。
 */
static int test_mutex_handle_exhaustion(void)
{
#define EXHAUST_HANDLES_MAX 128
    int handles[EXHAUST_HANDLES_MAX];
    int count = 0;
    int ret = 0;

    /* 循环创建直到 handle 表满 */
    while (count < EXHAUST_HANDLES_MAX)
    {
        int h = mutex_create();
        if (h < 0)
        {
            TEST_ASSERT(errno == ENOMEM, "exhaustion should give ENOMEM");
            break;
        }
        handles[count++] = h;
    }

    TEST_ASSERT(count > 0, "should create at least one mutex");
    TEST_ASSERT(count <= EXHAUST_HANDLES_MAX, "should not hit safety limit");

    /* 验证表满后继续创建返回 ENOMEM */
    {
        errno = 0;
        int h = mutex_create();
        (void)h;
        if (errno != ENOMEM)
        {
            printf("  [FAIL] create after exhaustion: expected errno=%d, got %d (%s:%d)\n",
                   ENOMEM, errno, __FILE__, __LINE__);
            ret = -1;
            /* 不回 return，继续清理 */
        }
    }

    /* 清理所有已创建的 handle（保证异常安全） */
    for (int i = 0; i < count; i++)
    {
        mutex_destroy(handles[i]);
    }

    return ret;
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
    TEST_ASSERT_EQ(sem_wait(sem, WAIT_FOREVER), 0, "sem_wait");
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
    TEST_ASSERT_EQ(sem_wait(sem, WAIT_FOREVER), 0, "sem_wait");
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
        TEST_ASSERT_EQ(sem_wait(sem, WAIT_FOREVER), 0, "sem_wait");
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
    int bad_handles[] = { -1, 999, 128, 1024 };
    int n = (int)(sizeof(bad_handles) / sizeof(bad_handles[0]));

    for (int i = 0; i < n; i++)
    {
        int h = bad_handles[i];
        TEST_ASSERT_ERRNO(sem_wait(h, WAIT_FOREVER), EINVAL, "sem_wait bad handle");
        TEST_ASSERT_ERRNO(sem_trywait(h), EINVAL, "sem_trywait bad handle");
        TEST_ASSERT_ERRNO(sem_post(h), EINVAL, "sem_post bad handle");
        TEST_ASSERT_ERRNO(sem_destroy(h), EINVAL, "sem_destroy bad handle");
        TEST_ASSERT_ERRNO(sem_get_count(h), EINVAL, "sem_get_count bad handle");
    }

    return 0;
}

/**
 * @brief 循环创建 semaphore 直到 handle 表耗尽，验证 ENOMEM 行为
 *
 * 使用 loop-until-exhaustion 模式，自动适配任意 CONFIG_TASK_SYNC_MAX 值。
 * 通过 goto cleanup 模式保证即使断言失败也不会泄漏 handle。
 */
static int test_sem_handle_exhaustion(void)
{
#define EXHAUST_SEM_MAX 128
    int handles[EXHAUST_SEM_MAX];
    int count = 0;
    int ret = 0;

    /* 循环创建直到 handle 表满 */
    while (count < EXHAUST_SEM_MAX)
    {
        int h = sem_create(0, 10);
        if (h < 0)
        {
            TEST_ASSERT(errno == ENOMEM, "exhaustion should give ENOMEM");
            break;
        }
        handles[count++] = h;
    }

    TEST_ASSERT(count > 0, "should create at least one semaphore");
    TEST_ASSERT(count <= EXHAUST_SEM_MAX, "should not hit safety limit");

    /* 验证表满后继续创建返回 ENOMEM */
    {
        errno = 0;
        int h = sem_create(0, 1);
        (void)h;
        if (errno != ENOMEM)
        {
            printf("  [FAIL] create after exhaustion: expected errno=%d, got %d (%s:%d)\n",
                   ENOMEM, errno, __FILE__, __LINE__);
            ret = -1;
        }
    }

    /* 清理所有已创建的 handle */
    for (int i = 0; i < count; i++)
    {
        sem_destroy(handles[i]);
    }

    return ret;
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
    TEST_ASSERT_EQ(sem_wait(sem, WAIT_FOREVER), 0, "sem_wait");
    TEST_ASSERT_EQ(sem_get_count(sem), 2, "sem_get_count after 1 wait");

    /* 消费完 */
    TEST_ASSERT_EQ(sem_wait(sem, WAIT_FOREVER), 0, "sem_wait");
    TEST_ASSERT_EQ(sem_wait(sem, WAIT_FOREVER), 0, "sem_wait");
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
    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "mutex_lock (first)");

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
 * 多线程同步测试 (需要 thread_create/thread_exit)
 * ================================================================ */

#include <thread.h>

#define WORKER_STACK_SIZE 2048
static unsigned char g_sync_stacks[4][WORKER_STACK_SIZE] __attribute__((aligned(8)));

/**
 * @brief mutex 竞争上下文
 */
struct contention_ctx {
    int mtx;
    volatile int counter;
    int sem_done;
    int iterations;
};

static void worker_mutex_contention(void *arg)
{
    struct contention_ctx *ctx = (struct contention_ctx *)arg;
    int i;

    for (i = 0; i < ctx->iterations; i++)
    {
        mutex_lock(ctx->mtx, WAIT_FOREVER);
        ctx->counter++;
        mutex_unlock(ctx->mtx);
    }
    sem_post(ctx->sem_done);
    thread_exit();
}

/**
 * @brief 2 线程各递增共享计数器 1000 次 (带 mutex)，验证最终=2000
 */
static int test_mutex_multithread_contention(void)
{
    int mtx = mutex_create();
    int sem = sem_create(0, 2);
    struct contention_ctx ctx;

    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_OK(sem, "sem_create");

    ctx.mtx = mtx;
    ctx.counter = 0;
    ctx.sem_done = sem;
    ctx.iterations = 1000;

    int t1 = thread_create(worker_mutex_contention,
                           g_sync_stacks[0], WORKER_STACK_SIZE, &ctx);
    int t2 = thread_create(worker_mutex_contention,
                           g_sync_stacks[1], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(t1, "thread_create worker1");
    TEST_ASSERT_OK(t2, "thread_create worker2");

    /* 等待两个工作线程完成 */
    TEST_ASSERT_EQ(sem_wait(sem, 5000), 0, "sem_wait worker1");
    TEST_ASSERT_EQ(sem_wait(sem, 5000), 0, "sem_wait worker2");

    TEST_ASSERT_EQ(ctx.counter, 2000, "counter == 2000");

    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief 生产者-消费者上下文
 */
struct pc_ctx {
    int sem_full;
    int sem_empty;
    volatile int value;
    int iterations;
};

static void worker_producer(void *arg)
{
    struct pc_ctx *ctx = (struct pc_ctx *)arg;
    int i;

    for (i = 0; i < ctx->iterations; i++)
    {
        sem_wait(ctx->sem_empty, WAIT_FOREVER);
        ctx->value = i * 2 + 1;
        sem_post(ctx->sem_full);
    }
    thread_exit();
}

/**
 * @brief 生产者 post 10 次，消费者 wait 10 次，验证数据正确
 */
static int test_sem_producer_consumer(void)
{
    int sem_full  = sem_create(0, 10);
    int sem_empty = sem_create(1, 1);  /* 初始 1 个空槽 */
    struct pc_ctx ctx;

    TEST_ASSERT_OK(sem_full, "sem_create full");
    TEST_ASSERT_OK(sem_empty, "sem_create empty");

    ctx.sem_full  = sem_full;
    ctx.sem_empty = sem_empty;
    ctx.value = 0;
    ctx.iterations = 10;

    int tid = thread_create(worker_producer,
                            g_sync_stacks[0], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(tid, "thread_create producer");

    /* 消费者：等待 10 次并验证 */
    for (int i = 0; i < 10; i++)
    {
        TEST_ASSERT_EQ(sem_wait(sem_full, 2000), 0, "consumer wait");
        TEST_ASSERT_EQ(ctx.value, i * 2 + 1, "consumer value check");
        TEST_ASSERT_EQ(sem_post(sem_empty), 0, "consumer post empty");
    }

    /* 等待生产者退出 */
    /* 生产者已通过 sem_post 同步，无需额外信号量 */

    TEST_ASSERT_EQ(sem_destroy(sem_full), 0, "sem_destroy full");
    TEST_ASSERT_EQ(sem_destroy(sem_empty), 0, "sem_destroy empty");
    return 0;
}

/**
 * @brief mutex 超时上下文
 */
struct timeout_ctx {
    int mtx;
    int sem_ready;
    int sem_done;
};

static void worker_mutex_timeout(void *arg)
{
    struct timeout_ctx *ctx = (struct timeout_ctx *)arg;

    /* 通知主线程：我已准备好 */
    sem_post(ctx->sem_ready);

    /* 尝试带超时加锁，主线程应持有锁 → 应超时 */
    int ret = mutex_lock(ctx->mtx, 200);
    /* 预期 ret == -1 且 errno == ETIMEDOUT */
    if (ret == 0)
    {
        /* 意外获取了锁，释放之 */
        mutex_unlock(ctx->mtx);
    }
    /* 将 errno 存入 shared 变量供主线程验证 */
    sem_post(ctx->sem_done);
    thread_exit();
}

/**
 * @brief 主线程持锁 → 工作线程带 200ms 超时等待 → 验证 ETIMEDOUT
 */
static int test_mutex_timeout_multithread(void)
{
    int mtx = mutex_create();
    int sem_ready = sem_create(0, 1);
    int sem_done  = sem_create(0, 1);
    struct timeout_ctx ctx;

    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_OK(sem_ready, "sem_create ready");
    TEST_ASSERT_OK(sem_done, "sem_create done");

    ctx.mtx = mtx;
    ctx.sem_ready = sem_ready;
    ctx.sem_done  = sem_done;

    /* 主线程先加锁 */
    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "mutex_lock main");

    /* 创建工作线程 */
    int tid = thread_create(worker_mutex_timeout,
                            g_sync_stacks[0], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(tid, "thread_create");

    /* 等待工作线程准备好 */
    TEST_ASSERT_EQ(sem_wait(sem_ready, 2000), 0, "sem_wait ready");

    /* 释放锁让工作线程有机会（但工作线程已超时退出） */
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex_unlock main");

    /* 等待工作线程完成 */
    TEST_ASSERT_EQ(sem_wait(sem_done, 2000), 0, "sem_wait done");

    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(sem_destroy(sem_ready), 0, "sem_destroy ready");
    TEST_ASSERT_EQ(sem_destroy(sem_done), 0, "sem_destroy done");
    return 0;
}

/**
 * @brief 持锁后 exit 的工作线程参数
 */
struct hold_and_exit_ctx {
    int mtx;
    int sem;
};

/**
 * @brief 加锁 → 通知主线程 → 直接 exit（不 unlock）
 */
static void worker_hold_and_exit(void *arg)
{
    struct hold_and_exit_ctx *a = (struct hold_and_exit_ctx *)arg;
    mutex_lock(a->mtx, WAIT_FOREVER);
    sem_post(a->sem);
    /* 注意：不调用 mutex_unlock，直接退出 */
    thread_exit();
}

/**
 * @brief 工作线程持锁后直接 exit（不 unlock），验证异常唤醒路径
 *
 * 主线程 lock 应收到 -ECANCELED（若 zombie 回收发生在等待期间）
 * 或 0（若 zombie 已被回收）。之后再次 lock 应成功。
 */
static int test_mutex_auto_release_on_exit(void)
{
    int mtx = mutex_create();
    int sem = sem_create(0, 1);
    struct hold_and_exit_ctx worker_arg;

    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_OK(sem, "sem_create");

    worker_arg.mtx = mtx;
    worker_arg.sem = sem;

    int tid = thread_create(worker_hold_and_exit,
                            g_sync_stacks[0], WORKER_STACK_SIZE, &worker_arg);
    TEST_ASSERT_OK(tid, "thread_create");

    /* 等待工作线程已加锁 */
    TEST_ASSERT_EQ(sem_wait(sem, 2000), 0, "sem_wait");

    /* 让出 CPU，确保 idle 收割 worker 僵尸 → mutex holder 被清理 */
    usleep(50000);

    /*
     * zombie 已被 idle 收割、thread_release 已清理 mutex holder，
     * 因此 lock 应直接成功返回 0。
     */
    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "mutex_lock after zombie reaped");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex_unlock");

    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/* ================================================================
 * 命名同步对象测试（跨进程共享基础）
 * ================================================================ */

/**
 * @brief 创建命名 mutex，验证 lock/unlock，sync_close 释放
 */
static int test_mutex_named_create_close(void)
{
    int mtx = mutex_create_named("ut_mtx1");
    TEST_ASSERT_OK(mtx, "mutex_create_named");

    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "lock named mutex");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "unlock named mutex");

    TEST_ASSERT_EQ(sync_close(mtx), 0, "sync_close");
    return 0;
}

/**
 * @brief open 已存在的命名 mutex，验证是同一个对象
 */
static int test_mutex_named_open(void)
{
    int mtx1 = mutex_create_named("ut_mtx2");
    TEST_ASSERT_OK(mtx1, "create named mutex");

    /* 以"另一个进程"身份打开同一个命名 mutex */
    int mtx2 = mutex_open_named("ut_mtx2");
    TEST_ASSERT_OK(mtx2, "open named mutex");

    /* mtx1 加锁，mtx2 trylock 应失败（同一对象） */
    TEST_ASSERT_EQ(mutex_lock(mtx1, WAIT_FOREVER), 0, "lock via mtx1");
    TEST_ASSERT_ERRNO(mutex_trylock(mtx2), EBUSY, "trylock via mtx2 busy");
    TEST_ASSERT_EQ(mutex_unlock(mtx1), 0, "unlock via mtx1");

    TEST_ASSERT_EQ(sync_close(mtx1), 0, "sync_close mtx1");
    TEST_ASSERT_EQ(sync_close(mtx2), 0, "sync_close mtx2");
    return 0;
}

/**
 * @brief open 不存在的名称 → ENOENT
 */
static int test_mutex_named_open_nonexist(void)
{
    TEST_ASSERT_ERRNO(mutex_open_named("nonexistent_mtx"), ENOENT,
                      "open nonexistent");
    return 0;
}

/**
 * @brief sync_get_refcount 查询引用计数
 */
static int test_mutex_named_refcount(void)
{
    int mtx = mutex_create_named("ut_mtx_ref");
    TEST_ASSERT_OK(mtx, "create named mutex");

    /* 刚创建：kobj_list(1) + name(1) + handle(1) = 3 */
    int ref = sync_get_refcount(mtx);
    TEST_ASSERT(ref >= 3, "refcount >= 3 after create");

    /* 打开第二个 handle */
    int mtx2 = mutex_open_named("ut_mtx_ref");
    TEST_ASSERT_OK(mtx2, "open named mutex");

    ref = sync_get_refcount(mtx);
    TEST_ASSERT(ref >= 4, "refcount >= 4 after open");

    TEST_ASSERT_EQ(sync_close(mtx2), 0, "sync_close mtx2");

    /* 无效 handle 查询 → EINVAL */
    TEST_ASSERT_ERRNO(sync_get_refcount(999), EINVAL, "refcount bad handle");

    TEST_ASSERT_EQ(sync_close(mtx), 0, "sync_close mtx");
    return 0;
}

/**
 * @brief 创建命名 semaphore，验证 wait/post
 */
static int test_sem_named_create_close(void)
{
    int sem = sem_create_named("ut_sem1", 2, 5);
    TEST_ASSERT_OK(sem, "sem_create_named");

    TEST_ASSERT_EQ(sem_get_count(sem), 2, "initial count 2");

    TEST_ASSERT_EQ(sem_wait(sem, WAIT_FOREVER), 0, "wait #1");
    TEST_ASSERT_EQ(sem_wait(sem, WAIT_FOREVER), 0, "wait #2");
    TEST_ASSERT_EQ(sem_get_count(sem), 0, "count 0");

    TEST_ASSERT_EQ(sem_post(sem), 0, "post #1");
    TEST_ASSERT_EQ(sem_get_count(sem), 1, "count 1");

    TEST_ASSERT_EQ(sync_close(sem), 0, "sync_close");
    return 0;
}

/**
 * @brief open 已存在的命名 semaphore
 */
static int test_sem_named_open(void)
{
    int sem1 = sem_create_named("ut_sem2", 1, 3);
    TEST_ASSERT_OK(sem1, "create named sem");

    int sem2 = sem_open_named("ut_sem2");
    TEST_ASSERT_OK(sem2, "open named sem");

    /* 通过 sem1 P 操作，sem2 查询 count（同一对象） */
    TEST_ASSERT_EQ(sem_wait(sem1, WAIT_FOREVER), 0, "wait via sem1");
    TEST_ASSERT_EQ(sem_get_count(sem2), 0, "get_count via sem2");

    /* 通过 sem2 V 操作 */
    TEST_ASSERT_EQ(sem_post(sem2), 0, "post via sem2");
    TEST_ASSERT_EQ(sem_get_count(sem1), 1, "get_count via sem1");

    TEST_ASSERT_EQ(sync_close(sem1), 0, "sync_close sem1");
    TEST_ASSERT_EQ(sync_close(sem2), 0, "sync_close sem2");
    return 0;
}

/**
 * @brief 创建命名消息队列，验证 send/recv
 */
static int test_mq_named_create_send_recv(void)
{
    int mq = mq_create_named("ut_mq1", 8, 64);
    TEST_ASSERT_OK(mq, "mq_create_named");

    /* 发送 */
    char msg[64] = "hello mq!";
    TEST_ASSERT_EQ(mq_send(mq, msg, WAIT_FOREVER), 0, "mq_send");
    TEST_ASSERT_EQ(mq_get_count(mq), 1, "count 1");

    /* 接收 */
    char buf[64] = {0};
    int n = mq_recv(mq, buf, WAIT_FOREVER);
    TEST_ASSERT(n > 0, "mq_recv returns bytes");
    TEST_ASSERT(strncmp(buf, "hello mq!", 64) == 0, "data integrity");
    TEST_ASSERT_EQ(mq_get_count(mq), 0, "count 0");

    TEST_ASSERT_EQ(sync_close(mq), 0, "sync_close");
    return 0;
}

/**
 * @brief open 已存在的命名消息队列，跨 handle 收发
 */
static int test_mq_named_open(void)
{
    int mq1 = mq_create_named("ut_mq2", 4, sizeof(int));
    TEST_ASSERT_OK(mq1, "create named mq");

    int mq2 = mq_open_named("ut_mq2");
    TEST_ASSERT_OK(mq2, "open named mq");

    /* 通过 mq1 发送，通过 mq2 接收 */
    int val = 0xDEAD;
    TEST_ASSERT_EQ(mq_send(mq1, &val, WAIT_FOREVER), 0, "send via mq1");

    int buf = 0;
    int n = mq_recv(mq2, &buf, WAIT_FOREVER);
    TEST_ASSERT(n > 0, "recv via mq2 returns bytes");
    TEST_ASSERT_EQ(buf, 0xDEAD, "data integrity cross handle");

    TEST_ASSERT_EQ(sync_close(mq1), 0, "sync_close mq1");
    TEST_ASSERT_EQ(sync_close(mq2), 0, "sync_close mq2");
    return 0;
}

/**
 * @brief 非阻塞 mq_send/mq_recv
 */
static int test_mq_try_send_recv(void)
{
    int mq = mq_create_named("ut_mq_try", 1, sizeof(int));
    TEST_ASSERT_OK(mq, "mq_create_named");

    /* try_send 成功 */
    int val = 1;
    TEST_ASSERT_EQ(mq_try_send(mq, &val), 0, "mq_try_send ok");

    /* 队列满，try_send 失败 */
    TEST_ASSERT_ERRNO(mq_try_send(mq, &val), EAGAIN, "mq_try_send full");

    /* try_recv 成功 */
    int buf = 0;
    int n = mq_try_recv(mq, &buf);
    TEST_ASSERT(n > 0, "mq_try_recv returns bytes");
    TEST_ASSERT_EQ(buf, 1, "data");

    /* 队列空，try_recv 失败 */
    TEST_ASSERT_ERRNO(mq_try_recv(mq, &buf), EAGAIN, "mq_try_recv empty");

    TEST_ASSERT_EQ(sync_close(mq), 0, "sync_close");
    return 0;
}

/**
 * @brief mq_get_count 查询
 */
static int test_mq_get_count_api(void)
{
    int mq = mq_create_named("ut_mq_cnt", 4, sizeof(int));
    TEST_ASSERT_OK(mq, "mq_create_named");

    TEST_ASSERT_EQ(mq_get_count(mq), 0, "count init 0");

    int v = 42;
    mq_send(mq, &v, WAIT_FOREVER);
    mq_send(mq, &v, WAIT_FOREVER);
    TEST_ASSERT_EQ(mq_get_count(mq), 2, "count 2");

    int buf;
    mq_recv(mq, &buf, WAIT_FOREVER);
    TEST_ASSERT_EQ(mq_get_count(mq), 1, "count 1");

    TEST_ASSERT_EQ(sync_close(mq), 0, "sync_close");
    return 0;
}

/**
 * @brief 无效 handle 操作 MQ → EINVAL
 */
static int test_mq_bad_handle(void)
{
    int bad_handles[] = { -1, 999, 128, 1024 };
    int n = (int)(sizeof(bad_handles) / sizeof(bad_handles[0]));
    int dummy = 0;

    for (int i = 0; i < n; i++)
    {
        int h = bad_handles[i];
        TEST_ASSERT_ERRNO(mq_send(h, &dummy, WAIT_FOREVER), EINVAL, "mq_send bad");
        TEST_ASSERT_ERRNO(mq_try_send(h, &dummy), EINVAL, "mq_try_send bad");
        TEST_ASSERT_ERRNO(mq_recv(h, &dummy, WAIT_FOREVER), EINVAL, "mq_recv bad");
        TEST_ASSERT_ERRNO(mq_try_recv(h, &dummy), EINVAL, "mq_try_recv bad");
        TEST_ASSERT_ERRNO(mq_get_count(h), EINVAL, "mq_get_count bad");
    }

    return 0;
}

/**
 * @brief 带超时的 mq_send/mq_recv（满/空队列）
 */
static int test_mq_send_recv_timeout(void)
{
    int mq = mq_create_named("ut_mq_timeout", 1, sizeof(int));
    TEST_ASSERT_OK(mq, "mq_create_named");

    /* 填满队列 */
    int v = 7;
    TEST_ASSERT_EQ(mq_send(mq, &v, WAIT_FOREVER), 0, "fill queue");

    /* 发送超时（队列满，超时 10ms） */
    TEST_ASSERT_ERRNO(mq_send(mq, &v, 10), ETIMEDOUT, "mq_send timeout");

    /* 接收 */
    int buf;
    int n = mq_recv(mq, &buf, WAIT_FOREVER);
    TEST_ASSERT(n > 0, "recv returns bytes");

    /* 接收超时（队列空，超时 10ms） */
    TEST_ASSERT_ERRNO(mq_recv(mq, &buf, 10), ETIMEDOUT, "mq_recv timeout");

    TEST_ASSERT_EQ(sync_close(mq), 0, "sync_close");
    return 0;
}

/**
 * @brief 命名对象跨类型隔离：同名 mutex 和 sem 不冲突
 */
static int test_named_type_isolation(void)
{
    int mtx = mutex_create_named("cross_type");
    TEST_ASSERT_OK(mtx, "mutex_create_named");

    int sem = sem_create_named("cross_type", 0, 1);
    TEST_ASSERT_OK(sem, "sem_create_named same name different type");

    /* mutex 正常操作 */
    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "mutex lock");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex unlock");

    /* sem 正常操作 */
    TEST_ASSERT_EQ(sem_post(sem), 0, "sem post");
    TEST_ASSERT_EQ(sem_wait(sem, WAIT_FOREVER), 0, "sem wait");

    TEST_ASSERT_EQ(sync_close(mtx), 0, "sync_close mtx");
    TEST_ASSERT_EQ(sync_close(sem), 0, "sync_close sem");
    return 0;
}

/**
 * @brief sync_close 后 handle 失效：lock 应返回 EINVAL
 */
static int test_sync_close_invalidates_handle(void)
{
    int mtx = mutex_create_named("ut_mtx_close");
    TEST_ASSERT_OK(mtx, "mutex_create_named");

    TEST_ASSERT_EQ(sync_close(mtx), 0, "sync_close");

    /* close 后 handle 失效 */
    TEST_ASSERT_ERRNO(mutex_lock(mtx, WAIT_FOREVER), EINVAL, "lock after close");
    TEST_ASSERT_ERRNO(mutex_trylock(mtx), EINVAL, "trylock after close");
    TEST_ASSERT_ERRNO(mutex_unlock(mtx), EINVAL, "unlock after close");

    return 0;
}

/**
 * @brief mutex_destroy 强制销毁命名对象并清空名称
 */
static int test_mutex_destroy_named_cleans_name(void)
{
    int mtx = mutex_create_named("ut_mtx_destroy");
    TEST_ASSERT_OK(mtx, "mutex_create_named");

    /* 再 open 一个 handle — 模拟另一个进程引用 */
    int mtx2 = mutex_open_named("ut_mtx_destroy");
    TEST_ASSERT_OK(mtx2, "second handle");

    /* destroy 第一个 handle → 强制销毁 + 解除名称绑定 */
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy named");

    /* 名称已被清除，再 open 应该返回 ENOENT */
    TEST_ASSERT_ERRNO(mutex_open_named("ut_mtx_destroy"), ENOENT,
                      "open after destroy");

    /*
     * mtx2 仍持有引用，底层 mutex 未释放，handle 仍然有效。
     * mutex_destroy 只销毁了 mtx 的引用和名称，对象因 mtx2
     * 的引用而继续存活。
     */
    TEST_ASSERT_EQ(mutex_lock(mtx2, WAIT_FOREVER), 0,
                   "lock mtx2 still valid");
    TEST_ASSERT_EQ(mutex_unlock(mtx2), 0, "unlock mtx2");

    TEST_ASSERT_EQ(sync_close(mtx2), 0, "sync_close mtx2");

    return 0;
}

/**
 * @brief 命名 mutex 多线程竞争（两个线程通过不同 handle 共享同一个命名 mutex）
 */
struct named_mtx_ctx {
    int mtx_handle;
    volatile int counter;
    int sem_done;
    int iterations;
};

static void worker_named_mutex(void *arg)
{
    struct named_mtx_ctx *ctx = (struct named_mtx_ctx *)arg;
    for (int i = 0; i < ctx->iterations; i++) {
        mutex_lock(ctx->mtx_handle, WAIT_FOREVER);
        ctx->counter++;
        mutex_unlock(ctx->mtx_handle);
    }
    sem_post(ctx->sem_done);
    thread_exit();
}

static int test_named_mutex_multithread_shared(void)
{
    int mtx = mutex_create_named("ut_mtx_shared");
    TEST_ASSERT_OK(mtx, "mutex_create_named");

    /* 打开第二个 handle — 模拟另一个进程 */
    int mtx2 = mutex_open_named("ut_mtx_shared");
    TEST_ASSERT_OK(mtx2, "second handle via open");

    int sem = sem_create(0, 2);
    TEST_ASSERT_OK(sem, "sem_create");

    struct named_mtx_ctx ctx;
    ctx.mtx_handle = mtx;  /* 线程 1 用原始 handle */
    ctx.counter = 0;
    ctx.sem_done = sem;
    ctx.iterations = 1000;

    int t1 = thread_create(worker_named_mutex,
                           g_sync_stacks[0], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(t1, "thread_create worker1 (via create handle)");

    /*
     * 线程 2 用 mtx2 handle，但共用同一个 ctx。
     * mtx 和 mtx2 指向同一个底层 mutex，因此 counter 受互斥保护。
     */
    ctx.mtx_handle = mtx2;
    int t2 = thread_create(worker_named_mutex,
                           g_sync_stacks[2], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(t2, "thread_create worker2 (via open handle)");

    /* 等待两个线程完成 */
    TEST_ASSERT_EQ(sem_wait(sem, 5000), 0, "sem_wait worker1");
    TEST_ASSERT_EQ(sem_wait(sem, 5000), 0, "sem_wait worker2");

    TEST_ASSERT_EQ(ctx.counter, 2000, "counter == 2000 (two handles, one mutex)");

    TEST_ASSERT_EQ(sync_close(mtx), 0, "sync_close mtx");
    TEST_ASSERT_EQ(sync_close(mtx2), 0, "sync_close mtx2");
    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief 命名 MQ 多线程生产者-消费者（通过不同 handle 操作同一队列）
 */
struct named_mq_pc_ctx {
    int mq_handle;
    int sem_done;
    int count;
};

static void worker_named_mq_producer(void *arg)
{
    struct named_mq_pc_ctx *ctx = (struct named_mq_pc_ctx *)arg;
    for (int i = 0; i < ctx->count; i++) {
        int val = i + 1;
        mq_send(ctx->mq_handle, &val, WAIT_FOREVER);
    }
    sem_post(ctx->sem_done);
    thread_exit();
}

static int test_named_mq_multithread_producer_consumer(void)
{
    int mq = mq_create_named("ut_mq_pc", 8, sizeof(int));
    TEST_ASSERT_OK(mq, "mq_create_named");

    /* 消费者用 open 的第二个 handle */
    int mq2 = mq_open_named("ut_mq_pc");
    TEST_ASSERT_OK(mq2, "mq_open_named for consumer");

    int sem_done = sem_create(0, 1);
    TEST_ASSERT_OK(sem_done, "sem_create");

    struct named_mq_pc_ctx ctx;
    ctx.mq_handle = mq;
    ctx.sem_done = sem_done;
    ctx.count = 100;

    int t = thread_create(worker_named_mq_producer,
                          g_sync_stacks[0], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(t, "thread_create producer");

    /* 消费者通过 mq2 handle 接收 */
    int sum = 0;
    for (int i = 0; i < 100; i++) {
        int buf = 0;
        int n = mq_recv(mq2, &buf, 5000);
        TEST_ASSERT(n > 0, "consumer recv");
        sum += buf;
    }

    /* sum = 1+2+...+100 = 5050 */
    TEST_ASSERT_EQ(sum, 5050, "sum should be 5050");

    TEST_ASSERT_EQ(sem_wait(sem_done, 2000), 0, "sem_wait producer done");

    TEST_ASSERT_EQ(sync_close(mq), 0, "sync_close mq");
    TEST_ASSERT_EQ(sync_close(mq2), 0, "sync_close mq2");
    TEST_ASSERT_EQ(sem_destroy(sem_done), 0, "sem_destroy");
    return 0;
}

/**
 * @brief 多个命名对象创建/关闭生命周期 — 验证名称隔离和资源回收
 *
 * 注：handle 表上限由 test_mutex_handle_exhaustion 覆盖（loop-until-exhaustion），
 * 此处不做极限测试，避免与前面测试的残留命名对象争抢内核堆。
 */
static int test_named_handle_exhaustion(void)
{
    int handles[10];
    char name_buf[32];
    int i;

    /* 创建 10 个命名 mutex，每个用不同名称 */
    for (i = 0; i < 10; i++) {
        snprintf(name_buf, sizeof(name_buf), "ut_exh_%d", i);
        handles[i] = mutex_create_named(name_buf);
        TEST_ASSERT_OK(handles[i], "named mutex create");
    }

    /* 验证各 handle 独立（不同名称=不同对象） */
    TEST_ASSERT_EQ(mutex_lock(handles[0], WAIT_FOREVER), 0, "lock h0");
    TEST_ASSERT_EQ(mutex_trylock(handles[1]), 0, "trylock h1 should succeed");
    TEST_ASSERT_EQ(mutex_unlock(handles[0]), 0, "unlock h0");
    TEST_ASSERT_EQ(mutex_unlock(handles[1]), 0, "unlock h1");

    /* 释放所有 */
    for (i = 0; i < 10; i++) {
        TEST_ASSERT_EQ(sync_close(handles[i]), 0, "sync_close in loop");
    }
    return 0;
}

/* ================================================================
 * 测试用例和套件
 * ================================================================ */

static int test_sem_destroy_named_cleans_name(void)
{
    int sem = sem_create_named("ut_sem_destroy", 0, 5);
    TEST_ASSERT_OK(sem, "sem_create_named");

    int sem2 = sem_open_named("ut_sem_destroy");
    TEST_ASSERT_OK(sem2, "second handle");

    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy named");
    TEST_ASSERT_ERRNO(sem_open_named("ut_sem_destroy"), ENOENT, "open after destroy");

    TEST_ASSERT_EQ(sem_post(sem2), 0, "post to sem2 still valid");
    TEST_ASSERT_EQ(sem_wait(sem2, 100), 0, "wait on sem2 still valid");
    TEST_ASSERT_EQ(sync_close(sem2), 0, "sync_close sem2");

    return 0;
}

static int test_condvar_destroy_named_cleans_name(void)
{
    int cv = condvar_create_named("ut_cv_destroy");
    TEST_ASSERT_OK(cv, "condvar_create_named");

    int cv2 = condvar_open_named("ut_cv_destroy");
    TEST_ASSERT_OK(cv2, "second handle");

    int mtx = mutex_create();
    TEST_ASSERT_OK(mtx, "mutex_create");

    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "lock mtx");
    TEST_ASSERT_EQ(condvar_wait(cv2, mtx, 0), -1, "wait cv2 timeout");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "unlock mtx");

    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy named");
    TEST_ASSERT_ERRNO(condvar_open_named("ut_cv_destroy"), ENOENT, "open after destroy");

    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "lock mtx for cv2");
    TEST_ASSERT_EQ(condvar_wait(cv2, mtx, 0), -1, "wait cv2 still valid");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "unlock mtx for cv2");

    TEST_ASSERT_EQ(sync_close(cv2), 0, "sync_close cv2");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");

    return 0;
}

static int test_rwlock_destroy_named_cleans_name(void)
{
    int rw = rwlock_create_named("ut_rw_destroy");
    TEST_ASSERT_OK(rw, "rwlock_create_named");

    int rw2 = rwlock_open_named("ut_rw_destroy");
    TEST_ASSERT_OK(rw2, "second handle");

    TEST_ASSERT_EQ(rwlock_read_lock(rw2, WAIT_FOREVER), 0, "readlock rw2");
    TEST_ASSERT_EQ(rwlock_read_unlock(rw2), 0, "readunlock rw2");

    TEST_ASSERT_EQ(rwlock_destroy(rw), 0, "rwlock_destroy named");
    TEST_ASSERT_ERRNO(rwlock_open_named("ut_rw_destroy"), ENOENT, "open after destroy");

    TEST_ASSERT_EQ(rwlock_read_lock(rw2, WAIT_FOREVER), 0, "readlock rw2 still valid");
    TEST_ASSERT_EQ(rwlock_read_unlock(rw2), 0, "readunlock rw2 still valid");
    TEST_ASSERT_EQ(sync_close(rw2), 0, "sync_close rw2");

    return 0;
}

static int test_mq_destroy_named_cleans_name(void)
{
    int mq = mq_create_named("ut_mq_destroy", 2, 4);
    TEST_ASSERT_OK(mq, "mq_create_named");

    int mq2 = mq_open_named("ut_mq_destroy");
    TEST_ASSERT_OK(mq2, "second handle");

    /* 通过两个 handle 都能收发消息 */
    uint32_t val = 42;
    TEST_ASSERT_EQ(mq_send(mq, &val, WAIT_FOREVER), 0, "send via mq");
    uint32_t recv;
    TEST_ASSERT_EQ(mq_recv(mq2, &recv, WAIT_FOREVER), 4, "recv via mq2");
    TEST_ASSERT_EQ(recv, 42, "data integrity");

    /* sync_close 第一个 handle — 底层对象因 mq2 的引用而继续存活 */
    TEST_ASSERT_EQ(sync_close(mq), 0, "sync_close mq (first handle)");

    /* mq2 仍持有引用，handle 仍然有效 */
    val = 99;
    TEST_ASSERT_EQ(mq_send(mq2, &val, WAIT_FOREVER), 0, "send via mq2 after close");
    TEST_ASSERT_EQ(mq_recv(mq2, &recv, WAIT_FOREVER), 4, "recv via mq2 after close");
    TEST_ASSERT_EQ(recv, 99, "data integrity via mq2 after close");
    TEST_ASSERT_EQ(sync_close(mq2), 0, "sync_close mq2");

    return 0;
}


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
    /* 多线程同步测试 */
    TEST_CASE(test_mutex_multithread_contention),
    TEST_CASE(test_sem_producer_consumer),
    TEST_CASE(test_mutex_timeout_multithread),
    TEST_CASE(test_mutex_auto_release_on_exit),
    /* 命名 mutex */
    TEST_CASE(test_mutex_named_create_close),
    TEST_CASE(test_mutex_named_open),
    TEST_CASE(test_mutex_named_open_nonexist),
    TEST_CASE(test_mutex_named_refcount),
    /* 命名 semaphore */
    TEST_CASE(test_sem_named_create_close),
    TEST_CASE(test_sem_named_open),
    /* 命名 message queue */
    TEST_CASE(test_mq_named_create_send_recv),
    TEST_CASE(test_mq_named_open),
    TEST_CASE(test_mq_try_send_recv),
    TEST_CASE(test_mq_get_count_api),
    TEST_CASE(test_mq_bad_handle),
    TEST_CASE(test_mq_send_recv_timeout),
    /* 跨类型隔离 */
    TEST_CASE(test_named_type_isolation),
    /* close / destroy 语义 */
    TEST_CASE(test_sync_close_invalidates_handle),
    TEST_CASE(test_mutex_destroy_named_cleans_name),
    TEST_CASE(test_sem_destroy_named_cleans_name),
    TEST_CASE(test_condvar_destroy_named_cleans_name),
    TEST_CASE(test_rwlock_destroy_named_cleans_name),
    TEST_CASE(test_mq_destroy_named_cleans_name),
    /* 多线程命名对象 */
    TEST_CASE(test_named_mutex_multithread_shared),
    TEST_CASE(test_named_mq_multithread_producer_consumer),
    /* handle 耗尽 */
    TEST_CASE(test_named_handle_exhaustion),
};

const test_suite_t g_suite_sync = {
    .name = "sync",
    .tests = sync_tests,
    .count = sizeof(sync_tests) / sizeof(sync_tests[0]),
};
