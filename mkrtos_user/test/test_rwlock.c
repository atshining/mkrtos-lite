/**
 * @file test_rwlock.c
 * @brief 用户态读写锁系统调用测试
 *
 * 测试 rwlock 的创建、读锁/写锁、解锁、销毁全生命周期。
 * 当前启用测试均为单线程，覆盖锁语义和错误路径。
 * 跨线程并发/互斥测试见文件末尾 #if 0 块（待 RTOS 线程回收 bug 修复后启用）。
 */

#include "test_fw.h"
#include <sync.h>
#include <thread.h>
#include <unistd.h>
#include <string.h>

#define RWLOCK_MUL_THREAD_TEST 1
/* ================================================================
 * 跨线程测试用栈（可编译期配置）
 *
 * CONFIG_RWLOCK_TEST_THREADS     — 最大并发线程数 (默认 6)
 * CONFIG_RWLOCK_TEST_STACK_SIZE  — 每线程栈大小字节数 (默认 2048)
 *
 * 当前仅被 #if 0 块中的跨线程测试引用。
 * 可通过编译参数覆盖： -DCONFIG_RWLOCK_TEST_THREADS=8
 * ================================================================ */
#ifndef CONFIG_RWLOCK_TEST_THREADS
#define CONFIG_RWLOCK_TEST_THREADS 6
#endif
#ifndef CONFIG_RWLOCK_TEST_STACK_SIZE
#define CONFIG_RWLOCK_TEST_STACK_SIZE 1500
#endif
static char g_rwlock_stacks[CONFIG_RWLOCK_TEST_THREADS][CONFIG_RWLOCK_TEST_STACK_SIZE] __attribute__((aligned(8)));

/* ================================================================
 * 基本创建/销毁
 * ================================================================ */

static int test_rwlock_create_destroy(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");
    TEST_ASSERT_EQ(rwlock_destroy(rw), 0, "rwlock_destroy");
    return 0;
}

static int test_rwlock_double_destroy(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");
    TEST_ASSERT_EQ(rwlock_destroy(rw), 0, "rwlock_destroy (first)");
    TEST_ASSERT_ERRNO(rwlock_destroy(rw), EINVAL, "rwlock_destroy (second)");
    return 0;
}

/* ================================================================
 * 无效 handle
 * ================================================================ */

static int test_rwlock_bad_handle(void)
{
    int bad_handles[] = { -1, 999, 128, 1024 };
    int n = (int)(sizeof(bad_handles) / sizeof(bad_handles[0]));

    for (int i = 0; i < n; i++)
    {
        int h = bad_handles[i];
        TEST_ASSERT_ERRNO(rwlock_read_lock(h, 0), EINVAL, "read_lock bad handle");
        TEST_ASSERT_ERRNO(rwlock_read_unlock(h), EINVAL, "read_unlock bad handle");
        TEST_ASSERT_ERRNO(rwlock_write_lock(h, 0), EINVAL, "write_lock bad handle");
        TEST_ASSERT_ERRNO(rwlock_write_unlock(h), EINVAL, "write_unlock bad handle");
        TEST_ASSERT_ERRNO(rwlock_destroy(h), EINVAL, "destroy bad handle");
    }
    return 0;
}

/* ================================================================
 * 读锁基本操作
 * ================================================================ */

static int test_rwlock_read_lock_unlock(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    TEST_ASSERT_EQ(rwlock_read_lock(rw, WAIT_FOREVER), 0, "read_lock (wait forever)");
    TEST_ASSERT_EQ(rwlock_read_unlock(rw), 0, "read_unlock");

    TEST_ASSERT_EQ(rwlock_read_lock(rw, 0), 0, "read_lock (no wait)");
    TEST_ASSERT_EQ(rwlock_read_unlock(rw), 0, "read_unlock");

    TEST_ASSERT_EQ(rwlock_destroy(rw), 0, "rwlock_destroy");
    return 0;
}

/* ================================================================
 * 写锁基本操作
 * ================================================================ */

static int test_rwlock_write_lock_unlock(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    TEST_ASSERT_EQ(rwlock_write_lock(rw, WAIT_FOREVER), 0, "write_lock (wait forever)");
    TEST_ASSERT_EQ(rwlock_write_unlock(rw), 0, "write_unlock");

    TEST_ASSERT_EQ(rwlock_write_lock(rw, 0), 0, "write_lock (no wait)");
    TEST_ASSERT_EQ(rwlock_write_unlock(rw), 0, "write_unlock");

    TEST_ASSERT_EQ(rwlock_destroy(rw), 0, "rwlock_destroy");
    return 0;
}

/* ================================================================
 * trylock 测试
 * ================================================================ */

static int test_rwlock_read_trylock(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    /* 空闲时成功 */
    TEST_ASSERT_EQ(rwlock_read_trylock(rw), 0, "read_trylock free");
    rwlock_read_unlock(rw);

    /* 递归读锁：多读者允许 */
    rwlock_read_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_EQ(rwlock_read_trylock(rw), 0, "read_trylock while read-locked (multi-reader)");
    rwlock_read_unlock(rw);
    rwlock_read_unlock(rw);

    /* 写者自我读锁 → 死锁 */
    rwlock_write_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_ERRNO(rwlock_read_trylock(rw), EDEADLK, "read_trylock self write-held → EDEADLK");
    rwlock_write_unlock(rw);

    TEST_ASSERT_EQ(rwlock_destroy(rw), 0, "rwlock_destroy");
    return 0;
}

static int test_rwlock_write_trylock(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    /* 空闲时成功 */
    TEST_ASSERT_EQ(rwlock_write_trylock(rw), 0, "write_trylock free");
    rwlock_write_unlock(rw);

    /* 读者持有 → 写 trylock 失败 */
    rwlock_read_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_ERRNO(rwlock_write_trylock(rw), EBUSY, "write_trylock while read-locked → EBUSY");
    rwlock_read_unlock(rw);

    /* 自我重复写锁 → 死锁 */
    rwlock_write_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_ERRNO(rwlock_write_trylock(rw), EDEADLK, "write_trylock self write-held → EDEADLK");
    rwlock_write_unlock(rw);

    TEST_ASSERT_EQ(rwlock_destroy(rw), 0, "rwlock_destroy");
    return 0;
}

/* ================================================================
 * 读写互斥（单线程语义验证）
 * ================================================================ */

static int test_rwlock_read_write_exclusion(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    /* 读锁持有的同时尝试写锁 → 应失败 (EBUSY) */
    rwlock_read_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_ERRNO(rwlock_write_trylock(rw), EBUSY,
                      "write_trylock while read-locked → EBUSY");
    rwlock_read_unlock(rw);

    /* 写锁持有的同时尝试读锁 → 应死锁 (EDEADLK) */
    rwlock_write_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_ERRNO(rwlock_read_trylock(rw), EDEADLK,
                      "read_trylock while write-locked → EDEADLK");
    rwlock_write_unlock(rw);

    /* 读-写-读交替操作：验证状态正确恢复 */
    TEST_ASSERT_EQ(rwlock_read_lock(rw, WAIT_FOREVER), 0, "read_lock after write");
    rwlock_read_unlock(rw);
    TEST_ASSERT_EQ(rwlock_write_lock(rw, WAIT_FOREVER), 0, "write_lock after read");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 递归读锁 / 平衡解锁
 * ================================================================ */

static int test_rwlock_nested_read(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    /* 三次嵌套读锁 */
    TEST_ASSERT_EQ(rwlock_read_lock(rw, WAIT_FOREVER), 0, "nested read #1");
    TEST_ASSERT_EQ(rwlock_read_lock(rw, WAIT_FOREVER), 0, "nested read #2");
    TEST_ASSERT_EQ(rwlock_read_lock(rw, WAIT_FOREVER), 0, "nested read #3");

    /* 三次解锁 */
    TEST_ASSERT_EQ(rwlock_read_unlock(rw), 0, "read_unlock #1");
    TEST_ASSERT_EQ(rwlock_read_unlock(rw), 0, "read_unlock #2");
    TEST_ASSERT_EQ(rwlock_read_unlock(rw), 0, "read_unlock #3");

    /* 解锁后应能获取写锁 */
    TEST_ASSERT_EQ(rwlock_write_trylock(rw), 0, "write_trylock after nested reads");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 超时测试
 * ================================================================ */

static int test_rwlock_read_timeout(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    /* 空闲时立即成功 */
    TEST_ASSERT_EQ(rwlock_read_lock(rw, 100), 0, "read_lock free succeeds");
    rwlock_read_unlock(rw);

    /* 递归读锁（多读者）→ 超时参数应被忽略，仍成功 */
    rwlock_read_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_EQ(rwlock_read_lock(rw, 0), 0, "read_lock while read-locked (ns=0)");
    rwlock_read_unlock(rw);
    rwlock_read_unlock(rw);

    /* 写者自我读锁 → EDEADLK（死锁检测优先） */
    rwlock_write_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_ERRNO(rwlock_read_lock(rw, 50), EDEADLK,
                      "read_lock self write-held → EDEADLK");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

static int test_rwlock_write_timeout(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    /* 空闲时立即成功 */
    TEST_ASSERT_EQ(rwlock_write_lock(rw, 100), 0, "write_lock free succeeds");
    rwlock_write_unlock(rw);

    /* 读者持有 → 写锁超时失败 (ETIMEDOUT) */
    rwlock_read_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_ERRNO(rwlock_write_lock(rw, 50), ETIMEDOUT,
                      "write_lock while read-locked → ETIMEDOUT");
    rwlock_read_unlock(rw);

    /* 自我重复写锁 → EDEADLK */
    rwlock_write_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_ERRNO(rwlock_write_lock(rw, 50), EDEADLK,
                      "write_lock self write-held → EDEADLK");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 死锁检测
 * ================================================================ */

static int test_rwlock_deadlock(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    /* 写者不能降级为读者 */
    rwlock_write_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_ERRNO(rwlock_read_lock(rw, 0), EDEADLK,
                      "write→read downgrade → EDEADLK");
    rwlock_write_unlock(rw);

    /* 写者不能重复加写锁 */
    rwlock_write_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_ERRNO(rwlock_write_trylock(rw), EDEADLK,
                      "write→write re-lock → EDEADLK");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

/* ================================================================
 * 命名创建/打开
 * ================================================================ */

static int test_rwlock_named_create_open(void)
{
    int rw1, rw2;

    rw1 = rwlock_create_named("usrw_test1");
    TEST_ASSERT_OK(rw1, "rwlock_create_named");

    rw2 = rwlock_open_named("usrw_test1");
    TEST_ASSERT_OK(rw2, "rwlock_open_named");

    int ref1 = sync_get_refcount(rw1);
    TEST_ASSERT(ref1 >= 2, "refcount should be at least 2");

    sync_close(rw1);
    sync_close(rw2);
    return 0;
}

static int test_rwlock_named_open_nonexist(void)
{
    TEST_ASSERT_ERRNO(rwlock_open_named("nonexist_rwlock_test"),
                      ENOENT, "open_named nonexistent");
    return 0;
}

/* ================================================================
 * 状态查询
 * ================================================================ */

static int test_rwlock_get_count_free(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    TEST_ASSERT_EQ(rwlock_get_readers(rw), 0, "readers=0 when free");
    TEST_ASSERT_EQ(rwlock_is_writing(rw), 0, "writing=0 when free");

    rwlock_destroy(rw);
    return 0;
}

static int test_rwlock_get_count_read_locked(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    rwlock_read_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_EQ(rwlock_get_readers(rw), 1, "readers=1");
    TEST_ASSERT_EQ(rwlock_is_writing(rw), 0, "writing=0");
    rwlock_read_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

static int test_rwlock_get_count_write_locked(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    rwlock_write_lock(rw, WAIT_FOREVER);
    TEST_ASSERT_EQ(rwlock_get_readers(rw), 0, "readers=0");
    TEST_ASSERT_EQ(rwlock_is_writing(rw), 1, "writing=1");
    rwlock_write_unlock(rw);

    rwlock_destroy(rw);
    return 0;
}

static int test_rwlock_get_count_bad_handle(void)
{
    TEST_ASSERT_ERRNO(rwlock_get_count(-1), EINVAL, "get_count bad handle");
    TEST_ASSERT_ERRNO(rwlock_get_readers(999), EINVAL, "get_readers bad handle");
    TEST_ASSERT_ERRNO(rwlock_is_writing(128), EINVAL, "is_writing bad handle");
    return 0;
}

/* ================================================================
 * destroy 后 handle 失效
 * ================================================================ */

static int test_rwlock_destroy_invalidates_handle(void)
{
    int rw = rwlock_create();
    TEST_ASSERT_OK(rw, "rwlock_create");

    rwlock_write_lock(rw, WAIT_FOREVER);
    rwlock_write_unlock(rw);
    TEST_ASSERT_EQ(rwlock_destroy(rw), 0, "rwlock_destroy");

    /* destroy 后所有操作应返回 EINVAL */
    TEST_ASSERT_ERRNO(rwlock_read_lock(rw, 0), EINVAL, "read_lock after destroy");
    TEST_ASSERT_ERRNO(rwlock_write_lock(rw, 0), EINVAL, "write_lock after destroy");
    TEST_ASSERT_ERRNO(rwlock_read_unlock(rw), EINVAL, "read_unlock after destroy");
    TEST_ASSERT_ERRNO(rwlock_write_unlock(rw), EINVAL, "write_unlock after destroy");

    return 0;
}

/* ================================================================
 * [已屏蔽] 跨线程并发测试
 *
 * 以下测试验证跨线程读写互斥、多读者并发、写者优先、
 * 销毁唤醒等待者、生产者-消费者等场景。
 *
 * 因 RTOS 线程退出路径 (thread_exit_arch) 存在栈溢出 bug，
 * 暂时通过 #if 0 屏蔽。待 bug 修复后去除 #if 0 并将
 * 测试条目加入 rwlock_tests[] 数组即可启用。
 * ================================================================ */
#if RWLOCK_MUL_THREAD_TEST

/* 工作线程栈见文件顶部 CONFIG_RWLOCK_TEST_* 配置 */

/* ---- 读写互斥 ---- */

struct rw_excl_ctx {
    int rw;
    int sem_ready;
    int sem_done;
    volatile int phase;
};

static void rw_excl_writer(void *arg)
{
    struct rw_excl_ctx *ctx = (struct rw_excl_ctx *)arg;
    rwlock_write_lock(ctx->rw, WAIT_FOREVER);
    ctx->phase = 1;
    sem_post(ctx->sem_ready);
    sem_wait(ctx->sem_done, WAIT_FOREVER);
    rwlock_write_unlock(ctx->rw);
    thread_exit();
}

static void rw_excl_reader(void *arg)
{
    struct rw_excl_ctx *ctx = (struct rw_excl_ctx *)arg;
    usleep(10000);
    rwlock_read_lock(ctx->rw, WAIT_FOREVER);
    ctx->phase = 2;
    rwlock_read_unlock(ctx->rw);
    thread_exit();
}

static int test_rwlock_read_write_exclusion_xthread(void)
{
    struct rw_excl_ctx ctx;

    ctx.rw = rwlock_create();
    TEST_ASSERT_OK(ctx.rw, "rwlock_create");
    ctx.phase = 0;
    ctx.sem_ready = sem_create(0, 1);
    ctx.sem_done  = sem_create(0, 1);
    TEST_ASSERT_OK(ctx.sem_ready, "sem_create");
    TEST_ASSERT_OK(ctx.sem_done, "sem_create");

    thread_create(rw_excl_writer, g_rwlock_stacks[0], CONFIG_RWLOCK_TEST_STACK_SIZE, &ctx);
    sem_wait(ctx.sem_ready, WAIT_FOREVER);
    TEST_ASSERT(ctx.phase == 1, "writer should have acquired lock");

    thread_create(rw_excl_reader, g_rwlock_stacks[1], CONFIG_RWLOCK_TEST_STACK_SIZE, &ctx);
    usleep(20000);
    TEST_ASSERT(ctx.phase == 1, "reader should still be blocked");

    sem_post(ctx.sem_done);
    usleep(150000);
    TEST_ASSERT(ctx.phase == 2, "reader should have entered after writer released");

    sem_destroy(ctx.sem_ready);
    sem_destroy(ctx.sem_done);
    rwlock_destroy(ctx.rw);
    return 0;
}

/* ---- 多读者并发 ---- */

struct multi_reader_ctx {
    int rw;
    int sem_barrier;
    volatile int entered;
};

static void multi_reader_worker(void *arg)
{
    struct multi_reader_ctx *ctx = (struct multi_reader_ctx *)arg;
    rwlock_read_lock(ctx->rw, WAIT_FOREVER);
    ctx->entered++;
    sem_post(ctx->sem_barrier);
    usleep(50000);
    rwlock_read_unlock(ctx->rw);
    thread_exit();
}

static int test_rwlock_multi_readers_xthread(void)
{
    struct multi_reader_ctx ctx;

    ctx.rw = rwlock_create();
    TEST_ASSERT_OK(ctx.rw, "rwlock_create");
    ctx.entered = 0;
    ctx.sem_barrier = sem_create(0, 3);
    TEST_ASSERT_OK(ctx.sem_barrier, "sem_create");

    for (int i = 0; i < 3; i++)
        thread_create(multi_reader_worker, g_rwlock_stacks[i],
                      CONFIG_RWLOCK_TEST_STACK_SIZE, &ctx);

    for (int i = 0; i < 3; i++)
        TEST_ASSERT_EQ(sem_wait(ctx.sem_barrier, 5000), 0, "sem_wait for reader");

    TEST_ASSERT(ctx.entered == 3, "all 3 readers should hold read lock");
    usleep(100000);

    sem_destroy(ctx.sem_barrier);
    rwlock_destroy(ctx.rw);
    return 0;
}

/* ---- 销毁唤醒等待者 ---- */

struct destroy_ctx {
    int rw;
    int sem_ready;
    volatile int result;
    volatile int result_errno;
};

static void destroy_waiter_fn(void *arg)
{
    struct destroy_ctx *ctx = (struct destroy_ctx *)arg;
    sem_post(ctx->sem_ready);
    ctx->result = rwlock_read_lock(ctx->rw, WAIT_FOREVER);
    ctx->result_errno = errno;
    thread_exit();
}

static int test_rwlock_destroy_wakes_waiters_xthread(void)
{
    struct destroy_ctx ctx;

    ctx.rw = rwlock_create();
    TEST_ASSERT_OK(ctx.rw, "rwlock_create");
    ctx.result = 0;
    ctx.result_errno = 0;
    ctx.sem_ready = sem_create(0, 1);
    TEST_ASSERT_OK(ctx.sem_ready, "sem_create");

    rwlock_write_lock(ctx.rw, WAIT_FOREVER);
    thread_create(destroy_waiter_fn, g_rwlock_stacks[0], CONFIG_RWLOCK_TEST_STACK_SIZE, &ctx);
    sem_wait(ctx.sem_ready, WAIT_FOREVER);

    rwlock_destroy(ctx.rw);
    usleep(50000);

    TEST_ASSERT_EQ(ctx.result, -1, "waiter should get -1");
    TEST_ASSERT_EQ(ctx.result_errno, EIDRM, "errno should be EIDRM");
    sem_destroy(ctx.sem_ready);
    return 0;
}

/* ---- 写者优先 ---- */

struct wprio_ctx {
    int rw;
    volatile int order;
    volatile int next;
};

static void wprio_reader_fn(void *arg)
{
    struct wprio_ctx *ctx = (struct wprio_ctx *)arg;
    rwlock_read_lock(ctx->rw, WAIT_FOREVER);
    ctx->order = ctx->next++;
    rwlock_read_unlock(ctx->rw);
    thread_exit();
}

static void wprio_writer_fn(void *arg)
{
    struct wprio_ctx *ctx = (struct wprio_ctx *)arg;
    rwlock_write_lock(ctx->rw, WAIT_FOREVER);
    ctx->order = ctx->next++;
    rwlock_write_unlock(ctx->rw);
    thread_exit();
}

static int test_rwlock_writer_priority_xthread(void)
{
    struct wprio_ctx ctx;

    ctx.rw = rwlock_create();
    TEST_ASSERT_OK(ctx.rw, "rwlock_create");
    ctx.order = 0;
    ctx.next = 0;

    rwlock_read_lock(ctx.rw, WAIT_FOREVER);
    thread_create(wprio_writer_fn, g_rwlock_stacks[0], CONFIG_RWLOCK_TEST_STACK_SIZE, &ctx);
    usleep(10000);
    thread_create(wprio_reader_fn, g_rwlock_stacks[1], CONFIG_RWLOCK_TEST_STACK_SIZE, &ctx);
    usleep(10000);
    rwlock_read_unlock(ctx.rw);

    usleep(100000);
    TEST_ASSERT(ctx.next >= 2, "at least two should have finished");
    rwlock_destroy(ctx.rw);
    return 0;
}

/* ---- 生产者-消费者 ---- */

struct pc_ctx {
    int rw;
    volatile int data;
    volatile int readers_done;
    volatile int writers_done;
    volatile int running;
};

static void pc_reader(void *arg)
{
    struct pc_ctx *ctx = (struct pc_ctx *)arg;
    while (ctx->running)
    {
        rwlock_read_lock(ctx->rw, 100);
        if (errno == ETIMEDOUT) continue;
        volatile int d = ctx->data;
        (void)d;
        rwlock_read_unlock(ctx->rw);
        usleep(1000);
    }
    ctx->readers_done++;
    thread_exit();
}

static void pc_writer(void *arg)
{
    struct pc_ctx *ctx = (struct pc_ctx *)arg;
    while (ctx->running)
    {
        rwlock_write_lock(ctx->rw, 100);
        if (errno == ETIMEDOUT) continue;
        ctx->data++;
        rwlock_write_unlock(ctx->rw);
        usleep(5000);
    }
    ctx->writers_done++;
    thread_exit();
}

static int test_rwlock_producer_consumer_xthread(void)
{
    struct pc_ctx ctx;

    ctx.rw = rwlock_create();
    TEST_ASSERT_OK(ctx.rw, "rwlock_create");
    ctx.data = 0;
    ctx.readers_done = 0;
    ctx.writers_done = 0;
    ctx.running = 1;

    for (int i = 0; i < 3; i++)
        thread_create(pc_reader, g_rwlock_stacks[i], CONFIG_RWLOCK_TEST_STACK_SIZE, &ctx);
    for (int i = 0; i < 2; i++)
        thread_create(pc_writer, g_rwlock_stacks[3 + i], CONFIG_RWLOCK_TEST_STACK_SIZE, &ctx);

    usleep(200000);
    ctx.running = 0;
    usleep(100000);

    TEST_ASSERT(ctx.readers_done == 3, "all readers should exit");
    TEST_ASSERT(ctx.writers_done == 2, "all writers should exit");
    TEST_ASSERT(ctx.data > 0, "data should have been updated");
    rwlock_destroy(ctx.rw);
    return 0;
}

#endif /* 跨线程并发测试 */

/* ================================================================
 * 测试套件
 * ================================================================ */

static const test_case_t rwlock_tests[] = {
    TEST_CASE(test_rwlock_create_destroy),
    TEST_CASE(test_rwlock_double_destroy),
    TEST_CASE(test_rwlock_bad_handle),
    TEST_CASE(test_rwlock_read_lock_unlock),
    TEST_CASE(test_rwlock_write_lock_unlock),
    TEST_CASE(test_rwlock_read_trylock),
    TEST_CASE(test_rwlock_write_trylock),
    TEST_CASE(test_rwlock_read_write_exclusion),
    TEST_CASE(test_rwlock_nested_read),
    TEST_CASE(test_rwlock_read_timeout),
    TEST_CASE(test_rwlock_write_timeout),
    TEST_CASE(test_rwlock_deadlock),
    TEST_CASE(test_rwlock_named_create_open),
    TEST_CASE(test_rwlock_named_open_nonexist),
    TEST_CASE(test_rwlock_destroy_invalidates_handle),
    TEST_CASE(test_rwlock_get_count_free),
    TEST_CASE(test_rwlock_get_count_read_locked),
    TEST_CASE(test_rwlock_get_count_write_locked),
    TEST_CASE(test_rwlock_get_count_bad_handle),
#if RWLOCK_MUL_THREAD_TEST
    /* 以下跨线程测试待 RTOS 线程回收 bug 修复后启用 */
    TEST_CASE(test_rwlock_read_write_exclusion_xthread),
    TEST_CASE(test_rwlock_multi_readers_xthread),
    TEST_CASE(test_rwlock_destroy_wakes_waiters_xthread),
    TEST_CASE(test_rwlock_writer_priority_xthread),
    TEST_CASE(test_rwlock_producer_consumer_xthread),
#endif
};

const test_suite_t g_suite_rwlock = {
    .name = "rwlock",
    .tests = rwlock_tests,
    .count = sizeof(rwlock_tests) / sizeof(rwlock_tests[0]),
};
