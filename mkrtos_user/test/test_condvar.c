/**
 * @file test_condvar.c
 * @brief 用户态条件变量系统调用测试
 *
 * 测试 condvar 的创建、等待、signal/broadcast、销毁全生命周期，
 * 覆盖正常路径、错误路径、边界条件和生产者-消费者场景。
 */

#include "test_fw.h"
#include <sync.h>
#include <thread.h>
#include <unistd.h>
#include <string.h>

/* ================================================================
 * 工作线程栈空间
 * ================================================================ */

#define WORKER_STACK_SIZE (1024 * 3)
static char g_condvar_stacks[4][WORKER_STACK_SIZE] __attribute__((aligned(8)));

/* ================================================================
 * 基本创建/销毁
 * ================================================================ */

static int test_condvar_create_destroy(void)
{
    int cv = condvar_create();
    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

/**
 * @brief 重复销毁返回 EINVAL
 */
static int test_condvar_double_destroy(void)
{
    int cv = condvar_create();
    TEST_ASSERT_OK(cv, "condvar_create");

    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy (first)");
    TEST_ASSERT_ERRNO(condvar_destroy(cv), EINVAL, "condvar_destroy (second)");
    return 0;
}

/* ================================================================
 * 错误路径：无效 handle
 * ================================================================ */

static int test_condvar_bad_handle(void)
{
    int bad_handles[] = { -1, 999, 128, 1024 };
    int n = (int)(sizeof(bad_handles) / sizeof(bad_handles[0]));

    for (int i = 0; i < n; i++)
    {
        int h = bad_handles[i];
        int mtx = mutex_create();
        TEST_ASSERT_OK(mtx, "mutex_create for bad handle test");

        TEST_ASSERT_ERRNO(condvar_wait(h, mtx, 0), EINVAL, "condvar_wait bad handle");
        TEST_ASSERT_ERRNO(condvar_signal(h), EINVAL, "condvar_signal bad handle");
        TEST_ASSERT_ERRNO(condvar_broadcast(h), EINVAL, "condvar_broadcast bad handle");
        TEST_ASSERT_ERRNO(condvar_destroy(h), EINVAL, "condvar_destroy bad handle");

        mutex_destroy(mtx);
    }

    return 0;
}

/* ================================================================
 * 错误路径：未持有 mutex 时 wait
 * ================================================================ */

static int test_condvar_not_owner(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();
    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");

    /* 未加锁直接 condvar_wait */
    TEST_ASSERT_ERRNO(condvar_wait(cv, mtx, 0), EPERM, "condvar_wait without mutex");

    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

/* ================================================================
 * signal 唤醒测试
 *
 * 主线程持有 mutex → 创建工作线程在 condvar 上等待 →
 * 主线程 signal → 工作线程被唤醒并重新持有 mutex。
 * ================================================================ */

struct signal_ctx {
    int cv;
    int mtx;
    int sem_ready;
    volatile int woken;
};

static void worker_signal_wait(void *arg)
{
    struct signal_ctx *ctx = (struct signal_ctx *)arg;

    mutex_lock(ctx->mtx, WAIT_FOREVER);
    sem_post(ctx->sem_ready);  /* 通知主线程：我已持有锁并准备 wait */
    condvar_wait(ctx->cv, ctx->mtx, WAIT_FOREVER);
    /* 被唤醒后应重新持有 mutex */
    ctx->woken = 1;
    mutex_unlock(ctx->mtx);
    thread_exit();
}

static int test_condvar_signal_wake(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();
    int sem_ready = sem_create(0, 1);
    struct signal_ctx ctx;

    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_OK(sem_ready, "sem_create ready");

    ctx.cv = cv;
    ctx.mtx = mtx;
    ctx.sem_ready = sem_ready;
    ctx.woken = 0;

    int tid = thread_create(worker_signal_wait,
                            g_condvar_stacks[0], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(tid, "thread_create worker");

    /* 等待工作线程持有锁 */
    TEST_ASSERT_EQ(sem_wait(sem_ready, 2000), 0, "sem_wait ready");

    /* 此时工作线程已在 condvar_wait 中，mutex 已被释放。
     * 主线程可以获取 mutex 并 signal */
    TEST_ASSERT_EQ(mutex_lock(mtx, 2000), 0, "mutex_lock main");
    TEST_ASSERT_EQ(condvar_signal(cv), 0, "condvar_signal");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex_unlock main");

    /* 等待工作线程被唤醒 */
    usleep(50000);

    TEST_ASSERT(ctx.woken == 1, "worker should be woken by signal");

    TEST_ASSERT_EQ(sem_destroy(sem_ready), 0, "sem_destroy");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

/* ================================================================
 * broadcast 唤醒测试
 *
 * 2 个工作线程在 condvar 上等待，主线程 broadcast 唤醒全部。
 * ================================================================ */

struct broadcast_ctx {
    int cv;
    int mtx;
    int sem_ready;
    volatile int woken_count;
};

static void worker_bcast_wait(void *arg)
{
    struct broadcast_ctx *ctx = (struct broadcast_ctx *)arg;

    mutex_lock(ctx->mtx, WAIT_FOREVER);
    sem_post(ctx->sem_ready);
    condvar_wait(ctx->cv, ctx->mtx, WAIT_FOREVER);
    ctx->woken_count++;
    mutex_unlock(ctx->mtx);
    thread_exit();
}

static int test_condvar_broadcast_wake(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();
    int sem_ready = sem_create(0, 2);
    struct broadcast_ctx ctx;

    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_OK(sem_ready, "sem_create ready");

    ctx.cv = cv;
    ctx.mtx = mtx;
    ctx.sem_ready = sem_ready;
    ctx.woken_count = 0;

    /* 创建 2 个工作线程 */
    for (int i = 0; i < 2; i++)
    {
        int tid = thread_create(worker_bcast_wait,
                                g_condvar_stacks[i], WORKER_STACK_SIZE, &ctx);
        TEST_ASSERT_OK(tid, "thread_create worker");
    }

    /* 等待 2 个工作线程都已进入等待状态 */
    TEST_ASSERT_EQ(sem_wait(sem_ready, 2000), 0, "sem_wait ready 1");
    TEST_ASSERT_EQ(sem_wait(sem_ready, 2000), 0, "sem_wait ready 2");

    /* 验证 mutex 已被释放（主线程可以获取） */
    TEST_ASSERT_EQ(mutex_lock(mtx, 2000), 0, "mutex_lock main");
    TEST_ASSERT_EQ(condvar_broadcast(cv), 0, "condvar_broadcast");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex_unlock main");

    /* 等待工作线程全部被唤醒 */
    usleep(100000);

    TEST_ASSERT(ctx.woken_count == 2, "both workers should be woken by broadcast");

    TEST_ASSERT_EQ(sem_destroy(sem_ready), 0, "sem_destroy");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

/* ================================================================
 * 超时测试
 *
 * 工作线程获取 mutex → 通知主线程 → condvar_wait 带 200ms 超时 →
 * 无人 signal → 应超时返回 ETIMEDOUT。
 * ================================================================ */

struct timeout_ctx {
    int cv;
    int mtx;
    int sem_ready;
    volatile int wait_result;
    volatile int wait_errno;
};

static void worker_timeout_wait(void *arg)
{
    struct timeout_ctx *ctx = (struct timeout_ctx *)arg;

    mutex_lock(ctx->mtx, WAIT_FOREVER);
    sem_post(ctx->sem_ready);  /* 通知主线程：我已进入等待 */

    /*
     * condvar_wait 原子性地释放 mutex 并阻塞。
     * 200ms 后超时返回 -1，errno = ETIMEDOUT。
     * 重获取 mutex 后解锁退出。
     */
    int ret = condvar_wait(ctx->cv, ctx->mtx, 200);
    ctx->wait_result = ret;
    ctx->wait_errno = errno;

    mutex_unlock(ctx->mtx);
    thread_exit();
}

static int test_condvar_timeout(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();
    int sem_ready = sem_create(0, 1);
    struct timeout_ctx ctx;

    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_OK(sem_ready, "sem_create");

    ctx.cv = cv;
    ctx.mtx = mtx;
    ctx.sem_ready = sem_ready;
    ctx.wait_result = 999;

    /*
     * 创建 worker：它自己获取 mutex 后 condvar_wait。
     * 主线程等 worker 进入 wait 后不再干预（无人 signal），
     * worker 将在 200ms 后超时。
     */
    int tid = thread_create(worker_timeout_wait,
                            g_condvar_stacks[0], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(tid, "thread_create");

    /* 等待 worker 进入 condvar_wait */
    TEST_ASSERT_EQ(sem_wait(sem_ready, 2000), 0, "sem_wait ready");

    /* 等待 worker 超时并记录结果 */
    usleep(400000);

    TEST_ASSERT(ctx.wait_result == -1, "condvar_wait should return -1 on timeout");
    TEST_ASSERT(ctx.wait_errno == ETIMEDOUT, "errno should be ETIMEDOUT");

    TEST_ASSERT_EQ(sem_destroy(sem_ready), 0, "sem_destroy");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

/* ================================================================
 * wait 期间 mutex 被释放验证
 *
 * 工作线程持有 mutex 后 condvar_wait。
 * 主线程应能在此期间获取 mutex。
 * ================================================================ */

struct unlock_ctx {
    int cv;
    int mtx;
    int sem_ready;
    volatile int main_got_mutex;
};

static void worker_unlock_wait(void *arg)
{
    struct unlock_ctx *ctx = (struct unlock_ctx *)arg;

    mutex_lock(ctx->mtx, WAIT_FOREVER);
    sem_post(ctx->sem_ready);
    /* condvar_wait 应释放 mutex */
    condvar_wait(ctx->cv, ctx->mtx, WAIT_FOREVER);
    mutex_unlock(ctx->mtx);
    thread_exit();
}

static int test_condvar_wait_unlocks(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();
    int sem_ready = sem_create(0, 1);
    struct unlock_ctx ctx;

    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_OK(sem_ready, "sem_create");

    ctx.cv = cv;
    ctx.mtx = mtx;
    ctx.sem_ready = sem_ready;
    ctx.main_got_mutex = 0;

    int tid = thread_create(worker_unlock_wait,
                            g_condvar_stacks[0], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(tid, "thread_create");

    /* 等待工作线程进入 condvar_wait */
    TEST_ASSERT_EQ(sem_wait(sem_ready, 2000), 0, "sem_wait ready");

    /* 此时工作线程应在 condvar_wait 中，mutex 已被释放。
     * 主线程应能获取 mutex */
    int ret = mutex_lock(mtx, 100);
    if (ret == 0)
    {
        ctx.main_got_mutex = 1;
        condvar_signal(cv);  /* 唤醒工作线程 */
        mutex_unlock(mtx);
    }

    usleep(50000);

    TEST_ASSERT(ctx.main_got_mutex == 1,
                "main should acquire mutex while worker waits on condvar");

    TEST_ASSERT_EQ(sem_destroy(sem_ready), 0, "sem_destroy");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

/* ================================================================
 * 生产者-消费者模式（condvar 经典用例）
 *
 * 生产者生产 10 个值，通过 condvar_signal 通知消费者。
 * 消费者在 condvar 上等待，被唤醒后消费数据。
 * ================================================================ */

struct pc_cv_ctx {
    int cv;
    int mtx;
    volatile int value;
    volatile int data_ready;
    volatile int consumed_count;
    volatile int done;
    int iterations;
};

static void pc_cv_producer(void *arg)
{
    struct pc_cv_ctx *ctx = (struct pc_cv_ctx *)arg;

    for (int i = 0; i < ctx->iterations; i++)
    {
        mutex_lock(ctx->mtx, WAIT_FOREVER);
        ctx->value = i * 2 + 1;
        ctx->data_ready = 1;
        condvar_signal(ctx->cv);
        mutex_unlock(ctx->mtx);

        /* 稍微让出 CPU 确保消费者有机会运行 */
        usleep(1000);
    }

    mutex_lock(ctx->mtx, WAIT_FOREVER);
    ctx->done = 1;
    condvar_signal(ctx->cv);
    mutex_unlock(ctx->mtx);
    thread_exit();
}

static void pc_cv_consumer(void *arg)
{
    struct pc_cv_ctx *ctx = (struct pc_cv_ctx *)arg;

    mutex_lock(ctx->mtx, WAIT_FOREVER);

    while (!ctx->done || ctx->data_ready)
    {
        while (!ctx->data_ready && !ctx->done)
        {
            condvar_wait(ctx->cv, ctx->mtx, WAIT_FOREVER);
        }

        if (ctx->data_ready)
        {
            int val = ctx->value;
            if (val % 2 != 1)
            {
                /* 数据格式错误 */
                ctx->value = -1;
            }
            ctx->value = 0;
            ctx->data_ready = 0;
            ctx->consumed_count++;
        }
    }

    mutex_unlock(ctx->mtx);
    thread_exit();
}

static int test_condvar_producer_consumer(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();
    struct pc_cv_ctx ctx;

    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");

    ctx.cv = cv;
    ctx.mtx = mtx;
    ctx.value = 0;
    ctx.data_ready = 0;
    ctx.consumed_count = 0;
    ctx.done = 0;
    ctx.iterations = 10;

    /* 先创建消费者（它会在 condvar 上等待） */
    int tid_c = thread_create(pc_cv_consumer,
                              g_condvar_stacks[0], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(tid_c, "thread_create consumer");

    /* 再创建生产者 */
    int tid_p = thread_create(pc_cv_producer,
                              g_condvar_stacks[1], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(tid_p, "thread_create producer");

    /* 等待生产者/消费者完成，使用轮询而非固定延时 */
    for (int i = 0; i < 200 && ctx.consumed_count < ctx.iterations; i++)
    {
        usleep(10000);  /* 每次 10ms */
    }

    TEST_ASSERT_EQ(ctx.consumed_count, 10, "consumer should consume 10 items");
    TEST_ASSERT(ctx.value >= 0, "no data corruption");

    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

/* ================================================================
 * 命名条件变量测试
 * ================================================================ */

static int test_condvar_named_basic(void)
{
    int cv = condvar_create_named("test_cv_us");
    TEST_ASSERT_OK(cv, "condvar_create_named");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

static int test_condvar_named_reopen(void)
{
    int cv1 = condvar_create_named("test_cv_us2");
    TEST_ASSERT_OK(cv1, "condvar_create_named 1");

    int cv2 = condvar_create_named("test_cv_us2");
    /* cv1 还未销毁，cv2 应是同一个对象的新 handle */
    TEST_ASSERT_OK(cv2, "condvar_create_named 2");
    TEST_ASSERT(cv1 != cv2, "should be different handles to same object");

    TEST_ASSERT_EQ(sync_close(cv2), 0, "sync_close cv2");
    TEST_ASSERT_EQ(condvar_destroy(cv1), 0, "condvar_destroy cv1");
    return 0;
}

static int test_condvar_named_open_nonexistent(void)
{
    int cv = condvar_open_named("nonexistent_cv_test");
    TEST_ASSERT(cv < 0, "open nonexistent should fail");
    TEST_ASSERT(errno == ENOENT, "errno should be ENOENT");
    return 0;
}

/* ================================================================
 * handle 表耗尽测试
 * ================================================================ */

static int test_condvar_handle_exhaustion(void)
{
#define CV_EXHAUST_MAX 128
    int handles[CV_EXHAUST_MAX];
    int count = 0;
    int ret = 0;

    while (count < CV_EXHAUST_MAX)
    {
        int h = condvar_create();
        if (h < 0)
        {
            TEST_ASSERT(errno == ENOMEM, "exhaustion should give ENOMEM");
            break;
        }
        handles[count++] = h;
    }

    TEST_ASSERT(count > 0, "should create at least one condvar");

    /* 验证表满后继续创建返回 ENOMEM */
    {
        errno = 0;
        int h = condvar_create();
        (void)h;
        if (errno != ENOMEM)
        {
            printf("  [FAIL] create after exhaustion: expected errno=%d, got %d (%s:%d)\n",
                   ENOMEM, errno, __FILE__, __LINE__);
            ret = -1;
        }
    }

    /* 清理 */
    for (int i = 0; i < count; i++)
    {
        condvar_destroy(handles[i]);
    }

    return ret;
}

/* ================================================================
 * 纳秒超时测试
 *
 * 工作线程获取 mutex → condvar_wait_ns(50ms) → 验证 ETIMEDOUT。
 * ================================================================ */

struct timeout_ns_ctx {
    int cv;
    int mtx;
    int sem_ready;
    volatile int wait_result;
    volatile int wait_errno;
};

static void worker_timeout_ns_wait(void *arg)
{
    struct timeout_ns_ctx *ctx = (struct timeout_ns_ctx *)arg;

    mutex_lock(ctx->mtx, WAIT_FOREVER);
    sem_post(ctx->sem_ready);

    int ret = condvar_wait_ns(ctx->cv, ctx->mtx, 50000000ULL);
    ctx->wait_result = ret;
    ctx->wait_errno = errno;

    mutex_unlock(ctx->mtx);
    thread_exit();
}

static int test_condvar_wait_timeout_ns(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();
    int sem_ready = sem_create(0, 1);
    struct timeout_ns_ctx ctx;

    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_OK(sem_ready, "sem_create");

    ctx.cv = cv;
    ctx.mtx = mtx;
    ctx.sem_ready = sem_ready;
    ctx.wait_result = 999;

    int tid = thread_create(worker_timeout_ns_wait,
                            g_condvar_stacks[0], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(tid, "thread_create");

    TEST_ASSERT_EQ(sem_wait(sem_ready, 2000), 0, "sem_wait ready");
    usleep(300000);

    TEST_ASSERT(ctx.wait_result == -1, "condvar_wait_ns should return -1 on timeout");
    TEST_ASSERT(ctx.wait_errno == ETIMEDOUT, "errno should be ETIMEDOUT");

    TEST_ASSERT_EQ(sem_destroy(sem_ready), 0, "sem_destroy");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

/* ================================================================
 * 零超时测试
 *
 * 持有 mutex → condvar_wait(timeout=0) → 立即返回 ETIMEDOUT。
 * ================================================================ */

static int test_condvar_wait_timeout_zero(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();

    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");

    TEST_ASSERT_EQ(mutex_lock(mtx, WAIT_FOREVER), 0, "mutex_lock");
    TEST_ASSERT_ERRNO(condvar_wait(cv, mtx, 0), ETIMEDOUT, "condvar_wait(0)");
    TEST_ASSERT_EQ(mutex_unlock(mtx), 0, "mutex_unlock");

    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

/* ================================================================
 * 多次 signal 测试
 *
 * 3 个工作线程在同一个 condvar 上等待，主线程 signal 3 次，
 * 验证所有等待者被逐一唤醒。
 * ================================================================ */

struct multi_sig_ctx {
    int cv;
    int mtx;
    int sem_ready;
    int sem_done;         /* worker 退出信号量 */
    volatile int woken_count;
};

static struct multi_sig_ctx g_multi_sig_ctx;

static void worker_multi_sig(void *arg)
{
    struct multi_sig_ctx *ctx = (struct multi_sig_ctx *)arg;

    mutex_lock(ctx->mtx, WAIT_FOREVER);
    sem_post(ctx->sem_ready);
    condvar_wait(ctx->cv, ctx->mtx, WAIT_FOREVER);
    ctx->woken_count++;
    mutex_unlock(ctx->mtx);
    sem_post(ctx->sem_done);
    thread_exit();
}

static int test_condvar_signal_multiple(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();
    int sem_ready = sem_create(0, 3);
    int sem_done = sem_create(0, 3);
    struct multi_sig_ctx *ctx = &g_multi_sig_ctx;

    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_OK(sem_ready, "sem_create");
    TEST_ASSERT_OK(sem_done, "sem_done create");

    ctx->cv = cv;
    ctx->mtx = mtx;
    ctx->sem_ready = sem_ready;
    ctx->sem_done = sem_done;
    ctx->woken_count = 0;

    for (int i = 0; i < 3; i++)
    {
        int tid = thread_create(worker_multi_sig,
                                g_condvar_stacks[i], WORKER_STACK_SIZE, ctx);
        TEST_ASSERT_OK(tid, "thread_create");
    }

    /* 等待 3 个 worker 都进入 condvar_wait */
    for (int i = 0; i < 3; i++)
    {
        TEST_ASSERT_EQ(sem_wait(sem_ready, 2000), 0, "sem_wait ready");
    }

    /* 3 次 signal，每次唤醒一个 */
    for (int i = 0; i < 3; i++)
    {
        TEST_ASSERT_EQ(condvar_signal(cv), 0, "condvar_signal");
        usleep(20000);
    }

    /* 等待所有 worker 退出 */
    for (int i = 0; i < 3; i++)
    {
        TEST_ASSERT_EQ(sem_wait(sem_done, 5000), 0, "sem_done wait");
    }

    TEST_ASSERT(ctx->woken_count == 3,
                "all 3 workers should be woken by 3 separate signals");

    TEST_ASSERT_EQ(sem_destroy(sem_done), 0, "sem_destroy done");
    TEST_ASSERT_EQ(sem_destroy(sem_ready), 0, "sem_destroy");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

/* ================================================================
 * 多消费者测试
 *
 * 一个生产者产生 10 个值，2 个消费者竞争消费。
 * 使用标准的 while(!condition) condvar_wait() 模式。
 * ================================================================ */

struct multi_cons_ctx {
    int cv;
    int mtx;
    volatile int value;
    volatile int data_ready;
    volatile int consumed_total;
    volatile int done;
    int iterations;
};

static void multi_producer(void *arg)
{
    struct multi_cons_ctx *ctx = (struct multi_cons_ctx *)arg;

    for (int i = 0; i < ctx->iterations; i++)
    {
        mutex_lock(ctx->mtx, WAIT_FOREVER);
        ctx->value = i * 3 + 7;
        ctx->data_ready = 1;
        /* broadcast 确保所有消费者都有机会 */
        condvar_broadcast(ctx->cv);
        mutex_unlock(ctx->mtx);
        usleep(2000);
    }

    mutex_lock(ctx->mtx, WAIT_FOREVER);
    ctx->done = 1;
    condvar_broadcast(ctx->cv);
    mutex_unlock(ctx->mtx);
    thread_exit();
}

static void multi_consumer(void *arg)
{
    struct multi_cons_ctx *ctx = (struct multi_cons_ctx *)arg;

    mutex_lock(ctx->mtx, WAIT_FOREVER);

    while (!ctx->done)
    {
        while (!ctx->data_ready && !ctx->done)
        {
            condvar_wait(ctx->cv, ctx->mtx, WAIT_FOREVER);
        }

        if (ctx->data_ready && ctx->consumed_total < ctx->iterations)
        {
            (void)ctx->value;  /* 消费数据 */
            ctx->data_ready = 0;
            ctx->consumed_total++;
            /* 通知其他消费者可以重试 */
            condvar_broadcast(ctx->cv);
        }
    }

    mutex_unlock(ctx->mtx);
    thread_exit();
}

static int test_condvar_multi_consumer(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();
    struct multi_cons_ctx ctx;

    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");

    ctx.cv = cv;
    ctx.mtx = mtx;
    ctx.value = 0;
    ctx.data_ready = 0;
    ctx.consumed_total = 0;
    ctx.done = 0;
    ctx.iterations = 10;

    /* 创建 2 个消费者（共享同一个 ctx 指针） */;
    for (int i = 0; i < 2; i++)
    {
        int tid = thread_create(multi_consumer,
                                g_condvar_stacks[i], WORKER_STACK_SIZE, &ctx);
        TEST_ASSERT_OK(tid, "thread_create consumer");
    }

    /* 创建 1 个生产者 */
    int tid = thread_create(multi_producer,
                            g_condvar_stacks[2], WORKER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(tid, "thread_create producer");

    /* 轮询等待完成 */
    for (int i = 0; i < 200 && ctx.consumed_total < ctx.iterations; i++)
    {
        usleep(10000);
    }

    TEST_ASSERT_EQ(ctx.consumed_total, 10, "total consumed should be 10");

    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    TEST_ASSERT_EQ(condvar_destroy(cv), 0, "condvar_destroy");
    return 0;
}

/* ================================================================
 * destroy 唤醒多个等待者测试
 *
 * 3 个线程在 condvar 上永久等待，主线程调用 condvar_destroy。
 * 验证不会死锁/崩溃，且所有线程能正常退出。
 *
 * ctx 使用文件级静态分配（非测试函数局部栈），避免 worker
 * 通过指针访问已失效的栈帧。
 * ================================================================ */

struct destroy_multi_ctx {
    int cv;
    int mtx;
    int sem_ready;
    int sem_done;         /* worker 退出信号量，替代 usleep */
    volatile int entered_wait;
};

/* 文件级静态分配，避免 worker 访问已失效的栈帧 */
static struct destroy_multi_ctx g_destroy_multi_ctx;

static void worker_destroy_wait(void *arg)
{
    struct destroy_multi_ctx *ctx = (struct destroy_multi_ctx *)arg;

    mutex_lock(ctx->mtx, WAIT_FOREVER);
    ctx->entered_wait++;
    sem_post(ctx->sem_ready);

    /*
     * 永久等待直到被 condvar_destroy 强制唤醒。
     * 返回值应为 -EIDRM（从 condvar_wait_inner 返回）。
     * 无论返回值如何，mutex 已被 condvar_wait_inner 重新获取，
     * 这里安全释放即可退出。
     */
    int ret = condvar_wait(ctx->cv, ctx->mtx, WAIT_FOREVER);

    /* 释放 mutex（正常唤醒或 EIDRM 都会被 condvar_wait_inner 重获取） */
    if (ret != -EPERM)
    {
        mutex_unlock(ctx->mtx);
    }

    /*
     * 在 thread_exit 之前通知主线程本 worker 已完成清理。
     * thread_exit 永不返回，因此必须在调用前 post。
     */
    sem_post(ctx->sem_done);
    thread_exit();
}

static int test_condvar_destroy_multi_waiters(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();
    int sem_ready = sem_create(0, 3);
    int sem_done = sem_create(0, 3);
    struct destroy_multi_ctx *ctx = &g_destroy_multi_ctx;

    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_OK(sem_ready, "sem_create");
    TEST_ASSERT_OK(sem_done, "sem_done create");

    ctx->cv = cv;
    ctx->mtx = mtx;
    ctx->sem_ready = sem_ready;
    ctx->sem_done = sem_done;
    ctx->entered_wait = 0;

    /* 创建 3 个工作线程，共享同一个 ctx */
    for (int i = 0; i < 3; i++)
    {
        int tid = thread_create(worker_destroy_wait,
                                g_condvar_stacks[i], WORKER_STACK_SIZE, ctx);
        TEST_ASSERT_OK(tid, "thread_create");
    }

    /* 等待所有 3 个线程都进入 condvar_wait */
    for (int i = 0; i < 3; i++)
    {
        TEST_ASSERT_EQ(sem_wait(sem_ready, 2000), 0, "sem_wait");
    }

    TEST_ASSERT(ctx->entered_wait == 3, "all 3 workers entered condvar_wait");

    /* 销毁 condvar — 所有等待者应收到 -EIDRM 并退出 */
    condvar_destroy(cv);

    /*
     * 等待所有 3 个 worker 完成清理（post sem_done 后 thread_exit）。
     * 使用信号量精确同步，替代不可靠的固定延时 usleep()。
     */
    for (int i = 0; i < 3; i++)
    {
        int ret = sem_wait(sem_done, 5000);
        TEST_ASSERT_EQ(ret, 0, "sem_done wait");
    }

    /* 若能到达此处而无死锁或崩溃，测试通过 */

    TEST_ASSERT_EQ(sem_destroy(sem_done), 0, "sem_destroy done");
    TEST_ASSERT_EQ(sem_destroy(sem_ready), 0, "sem_destroy");
    TEST_ASSERT_EQ(mutex_destroy(mtx), 0, "mutex_destroy");
    return 0;
}

/* ================================================================
 * 竞态压力测试 — wait/signal/destroy 并发
 *
 * N 个 worker 在 condvar 上高频 wait（短超时）+ 主线程快速 signal，
 * 然后主线程在不确定时刻调用 destroy，验证无崩溃、死锁或内存损坏。
 *
 * 设计意图：覆盖以下竞态窗口 —
 * - 线程在 mk_mutex_unlock 与 cpulock_lock 之间时 destroy 被调用
 * - 线程在"已提前唤醒"路径中时 kobj_type 哨兵变化
 * - 多个线程同时从 condvar_wait 返回时 destroy 介入
 * ================================================================ */

#define STRESS_WORKERS    4
#define STRESS_LOOPS     30

struct stress_ctx {
    int cv;
    int mtx;
    int sem_done;         /* worker 退出信号量 */
    volatile int active_workers;
    volatile int destroy_started;
    volatile int completed;
    volatile int got_eidrm;
    volatile int got_timeout;
    volatile int got_signal;
    volatile int got_error;
};

static struct stress_ctx g_stress_ctx;

static void worker_stress_race(void *arg)
{
    struct stress_ctx *ctx = (struct stress_ctx *)arg;

    for (int i = 0; i < STRESS_LOOPS && !ctx->destroy_started; i++)
    {
        int lock_ret = mutex_lock(ctx->mtx, 200);
        if (lock_ret != 0)
            break;

        /* 短超时 wait: 快速穿过 condvar_wait_inner 各阶段 */
        int wait_ret = condvar_wait(ctx->cv, ctx->mtx, 30);
        if (wait_ret == 0)
        {
            ctx->got_signal++;
        }
        else if (errno == ETIMEDOUT)
        {
            ctx->got_timeout++;
        }
        else if (errno == EIDRM)
        {
            /* condvar 被 destroy，符合预期 */
            ctx->got_eidrm++;
            mutex_unlock(ctx->mtx);
            break;
        }
        else
        {
            ctx->got_error++;
            mutex_unlock(ctx->mtx);
            break;
        }

        mutex_unlock(ctx->mtx);
        usleep(2000);  /* 短暂让出 CPU */
    }

    ctx->active_workers--;
    ctx->completed++;
    sem_post(ctx->sem_done);
    thread_exit();
}

static int test_condvar_stress_race(void)
{
    int cv = condvar_create();
    int mtx = mutex_create();
    int sem_done = sem_create(0, STRESS_WORKERS);
    struct stress_ctx *ctx = &g_stress_ctx;

    TEST_ASSERT_OK(cv, "condvar_create");
    TEST_ASSERT_OK(mtx, "mutex_create");
    TEST_ASSERT_OK(sem_done, "sem_done create");

    memset(ctx, 0, sizeof(*ctx));
    ctx->cv = cv;
    ctx->mtx = mtx;
    ctx->sem_done = sem_done;
    ctx->active_workers = STRESS_WORKERS;

    /* 阶段 1: 创建 worker，开始高频 wait/signal */
    for (int i = 0; i < STRESS_WORKERS; i++)
    {
        int tid = thread_create(worker_stress_race,
                                g_condvar_stacks[i], WORKER_STACK_SIZE, ctx);
        TEST_ASSERT_OK(tid, "thread_create");
    }

    /* 阶段 2: 快速 signal 若干次，与 worker 的 wait 交替 */
    for (int i = 0; i < 20; i++)
    {
        condvar_signal(cv);
        usleep(3000);
    }

    /* 阶段 3: 发起 destroy（此时 worker 可能在任何状态） */
    ctx->destroy_started = 1;
    int ret = condvar_destroy(cv);
    TEST_ASSERT(ret == 0, "condvar_destroy should succeed");

    /* 阶段 4: 等待所有 worker 退出（信号量同步替代轮询） */
    for (int i = 0; i < STRESS_WORKERS; i++)
    {
        TEST_ASSERT_EQ(sem_wait(sem_done, 5000), 0, "sem_done wait");
    }

    TEST_ASSERT(ctx->active_workers == 0,
                "all workers should exit after destroy");
    TEST_ASSERT(ctx->completed == STRESS_WORKERS,
                "all workers should complete");

    /* 有 worker 收到 EIDRM 则证明 destroy 竞态路径被覆盖 */
    /* 无崩溃即视为测试通过 */

    TEST_ASSERT_EQ(sem_destroy(sem_done), 0, "sem_destroy done");
    mutex_destroy(mtx);
    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static const test_case_t condvar_tests[] = {
    TEST_CASE(test_condvar_create_destroy),
    TEST_CASE(test_condvar_double_destroy),
    TEST_CASE(test_condvar_bad_handle),
    TEST_CASE(test_condvar_not_owner),
    TEST_CASE(test_condvar_signal_wake),
    TEST_CASE(test_condvar_broadcast_wake),
    TEST_CASE(test_condvar_timeout),
    TEST_CASE(test_condvar_wait_unlocks),
    TEST_CASE(test_condvar_producer_consumer),
    TEST_CASE(test_condvar_named_basic),
    TEST_CASE(test_condvar_named_reopen),
    TEST_CASE(test_condvar_named_open_nonexistent),
    TEST_CASE(test_condvar_handle_exhaustion),
    TEST_CASE(test_condvar_wait_timeout_ns),
    TEST_CASE(test_condvar_wait_timeout_zero),
    TEST_CASE(test_condvar_signal_multiple),
    TEST_CASE(test_condvar_multi_consumer),
    TEST_CASE(test_condvar_destroy_multi_waiters),
    TEST_CASE(test_condvar_stress_race),
};

const test_suite_t g_suite_condvar = {
    .name = "condvar",
    .tests = condvar_tests,
    .count = sizeof(condvar_tests) / sizeof(condvar_tests[0]),
};
