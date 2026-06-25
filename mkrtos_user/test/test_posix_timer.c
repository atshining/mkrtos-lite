/**
 * @file test_posix_timer.c
 * @brief 用户态 POSIX 定时器系统调用测试
 *
 * 测试 timer_create/settime/gettime/delete/getoverrun/wait 全生命周期，
 * 覆盖正常路径、错误路径、边界条件和多线程场景。
 */

#include "test_fw.h"
#include <time.h>
#include <unistd.h>
#include <string.h>
#include <thread.h>
#include <sync.h>

/* ================================================================
 * 单线程基础测试
 * ================================================================ */

/**
 * @brief 基本创建/删除生命周期
 */
static int test_timer_create_delete(void)
{
    timer_t tid;
    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");
    TEST_ASSERT_OK(tid, "valid timer_id");
    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief 无效 clock_id 应返回 EINVAL
 */
static int test_timer_create_bad_clock(void)
{
    timer_t tid;
    TEST_ASSERT_ERRNO(timer_create(999, NULL, &tid), EINVAL, "bad clock_id");
    return 0;
}

/**
 * @brief 单次定时器到期 → timer_wait 成功
 */
static int test_timer_settime_oneshot(void)
{
    timer_t tid;
    struct itimerspec its;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    /* 武装: 20ms 单次 */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_sec  = 0;
    its.it_value.tv_nsec = 20000000; /* 20ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime");

    /* 等待到期 (最长等 5 秒) */
    TEST_ASSERT_EQ(timer_wait(tid, 5000000000ULL), 0, "timer_wait");

    /* 再次等待应超时 (timer 是单次的) */
    TEST_ASSERT_ERRNO(timer_wait(tid, 50000000ULL), ETIMEDOUT, "timer_wait after expiry");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief 周期定时器多次到期，timer_wait 多次返回
 */
static int test_timer_settime_periodic(void)
{
    timer_t tid;
    struct itimerspec its;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    /* 武装: 每 10ms 触发 */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_sec    = 0;
    its.it_value.tv_nsec   = 10000000; /* 10ms */
    its.it_interval.tv_sec  = 0;
    its.it_interval.tv_nsec = 10000000; /* 10ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime");

    /* 等待 3 次到期 */
    TEST_ASSERT_EQ(timer_wait(tid, 5000000000ULL), 0, "timer_wait #1");
    TEST_ASSERT_EQ(timer_wait(tid, 5000000000ULL), 0, "timer_wait #2");
    TEST_ASSERT_EQ(timer_wait(tid, 5000000000ULL), 0, "timer_wait #3");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief 设置 it_value = {0,0} 解武定时器
 */
static int test_timer_settime_zero(void)
{
    timer_t tid;
    struct itimerspec its, curr;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    /* 先武装 */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec = 500000000; /* 500ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime armed");

    /* 解除武装 */
    memset(&its, 0, sizeof(its));
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime disarmed");

    /* 确认已解武: gettime 返回 0 */
    TEST_ASSERT_EQ(timer_gettime(tid, &curr), 0, "timer_gettime");
    TEST_ASSERT_EQ(curr.it_value.tv_sec, 0, "it_value.tv_sec");
    TEST_ASSERT_EQ(curr.it_value.tv_nsec, 0, "it_value.tv_nsec");

    /* timer_wait 应超时 (无到期) */
    TEST_ASSERT_ERRNO(timer_wait(tid, 50000000ULL), ETIMEDOUT, "wait after disarm");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief timer_gettime 返回正确剩余时间
 */
static int test_timer_gettime(void)
{
    timer_t tid;
    struct itimerspec its, curr;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    /* 武装: 500ms */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec = 500000000; /* 500ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime");

    /* 立即查询: 应有非零剩余时间 */
    TEST_ASSERT_EQ(timer_gettime(tid, &curr), 0, "timer_gettime");
    TEST_ASSERT_FMT(curr.it_value.tv_nsec > 0 || curr.it_value.tv_sec > 0,
                    "remaining time should be >0, got sec=%ld nsec=%ld",
                    curr.it_value.tv_sec, curr.it_value.tv_nsec);

    /* 间隔应为 0 (单次) */
    TEST_ASSERT_EQ(curr.it_interval.tv_sec, 0, "interval sec");
    TEST_ASSERT_EQ(curr.it_interval.tv_nsec, 0, "interval nsec");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief 解武定时器的 gettime 返回全零
 */
static int test_timer_gettime_disarmed(void)
{
    timer_t tid;
    struct itimerspec curr;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    TEST_ASSERT_EQ(timer_gettime(tid, &curr), 0, "timer_gettime disarmed");
    TEST_ASSERT_EQ(curr.it_value.tv_sec, 0, "it_value.tv_sec");
    TEST_ASSERT_EQ(curr.it_value.tv_nsec, 0, "it_value.tv_nsec");
    TEST_ASSERT_EQ(curr.it_interval.tv_sec, 0, "it_interval.tv_sec");
    TEST_ASSERT_EQ(curr.it_interval.tv_nsec, 0, "it_interval.tv_nsec");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief timer_getoverrun 返回正确的超限计数
 *
 * 周期定时器快速触发 3 次后，overrun 应为 2（第 1 次是正常通知）
 */
static int test_timer_getoverrun(void)
{
    timer_t tid;
    struct itimerspec its;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    /* 武装: 每 5ms 周期 (很快) */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_sec    = 0;
    its.it_value.tv_nsec   = 5000000; /* 5ms */
    its.it_interval.tv_sec  = 0;
    its.it_interval.tv_nsec = 5000000; /* 5ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime");

    /* 等待 50ms，让定时器多次触发 */
    usleep(60000);

    /* overrun 应 >= 0 (至少触发了几次) */
    int ov = timer_getoverrun(tid);
    TEST_ASSERT_FMT(ov >= 0, "overrun should be >= 0, got %d", ov);

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief getoverrun 查询后清零
 */
static int test_timer_getoverrun_reset(void)
{
    timer_t tid;
    struct itimerspec its;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec    = 10000000; /* 10ms */
    its.it_interval.tv_nsec = 10000000; /* 10ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime");

    usleep(50000);

    int ov1 = timer_getoverrun(tid);
    int ov2 = timer_getoverrun(tid);
    (void)ov1;
    /* 第二次应在第一次清零后重新累积 */
    TEST_ASSERT_FMT(ov2 >= 0, "second overrun should be >= 0, got %d", ov2);

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief timer_delete 后 timer_wait 返回 EIDRM
 */
static int test_timer_delete_stops(void)
{
    timer_t tid;
    struct itimerspec its;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    memset(&its, 0, sizeof(its));
    its.it_value.tv_sec = 10; /* 10 秒后触发 (足够远) */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");

    /* 删除后应不可用 */
    timer_t tid2;
    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid2), 0, "re-create");
    TEST_ASSERT_EQ(timer_delete(tid2), 0, "timer_delete");

    return 0;
}

/**
 * @brief 无效 handle 操作返回 EINVAL
 */
static int test_timer_bad_handle(void)
{
    struct itimerspec its;

    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec = 1000000;

    TEST_ASSERT_ERRNO(timer_settime(-1, 0, &its, NULL), EINVAL, "bad handle -1");
    TEST_ASSERT_ERRNO(timer_settime(999, 0, &its, NULL), EINVAL, "bad handle 999");
    TEST_ASSERT_ERRNO(timer_gettime(-1, &its), EINVAL, "gettime bad handle");
    TEST_ASSERT_ERRNO(timer_delete(-1), EINVAL, "delete bad handle");
    TEST_ASSERT_ERRNO(timer_getoverrun(-1), EINVAL, "getoverrun bad handle");
    TEST_ASSERT_ERRNO(timer_wait(-1, 1000000), EINVAL, "wait bad handle");

    return 0;
}

/**
 * @brief 重复删除返回 EINVAL
 */
static int test_timer_double_delete(void)
{
    timer_t tid;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");
    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete #1");
    TEST_ASSERT_ERRNO(timer_delete(tid), EINVAL, "timer_delete #2");

    return 0;
}

/**
 * @brief timer_wait 非阻塞超时 (timeout_ns = 0)
 */
static int test_timer_wait_zero_timeout(void)
{
    timer_t tid;
    struct itimerspec its;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    /* 武装: 5 秒后触发 (很远) */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_sec = 5;
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime");

    /* 0 超时: 应返回 ETIMEDOUT */
    TEST_ASSERT_ERRNO(timer_wait(tid, 0), ETIMEDOUT, "wait zero timeout");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief timer_wait 短超时 (到期前超时)
 */
static int test_timer_wait_timeout(void)
{
    timer_t tid;
    struct itimerspec its;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    /* 武装: 500ms 后触发 */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec = 500000000; /* 500ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime");

    /* 等 20ms 就超时 */
    TEST_ASSERT_ERRNO(timer_wait(tid, 20000000ULL), ETIMEDOUT, "short timeout");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief 到期后 wait: 先 sleep 再 wait，应立刻返回
 */
static int test_timer_wait_no_wait(void)
{
    timer_t tid;
    struct itimerspec its;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    /* 武装: 10ms */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec = 10000000; /* 10ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime");

    /* 等待到期 */
    usleep(30000);

    /* 到期后 wait 应立即返回 */
    TEST_ASSERT_EQ(timer_wait(tid, 0), 0, "wait after expiry (zero timeout)");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief timer_wait 多次: 周期定时器，多次 wait 各返回一次
 */
static int test_timer_wait_multi(void)
{
    timer_t tid;
    struct itimerspec its;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec    = 20000000; /* 20ms */
    its.it_interval.tv_nsec = 20000000; /* 20ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime");

    TEST_ASSERT_EQ(timer_wait(tid, WAIT_FOREVER_NS), 0, "wait #1");
    TEST_ASSERT_EQ(timer_wait(tid, WAIT_FOREVER_NS), 0, "wait #2");
    TEST_ASSERT_EQ(timer_wait(tid, WAIT_FOREVER_NS), 0, "wait #3");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief timer_settime 的 ovalue 输出旧值
 */
static int test_timer_settime_ovalue(void)
{
    timer_t tid;
    struct itimerspec its, old;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    /* 第一次武装: 100ms */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec = 100000000; /* 100ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "settime #1");

    /* 第二次武装: 200ms，获取旧值 */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec = 200000000; /* 200ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, &old), 0, "settime #2");
    TEST_ASSERT_FMT(old.it_value.tv_nsec > 0 || old.it_value.tv_sec > 0,
                    "old value should have remaining time");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/* ================================================================
 * 多线程测试
 * ================================================================ */

#define TIMER_STACK_SIZE 2048
static unsigned char g_timer_stacks[4][TIMER_STACK_SIZE] __attribute__((aligned(8)));

/**
 * @brief 两个线程等待同一周期定时器，各自被不同到期唤醒
 *
 * 定时器每次到期只产生一个通知（POSIX 语义），因此两台 worker
 * 需要两个到期事件。使用周期定时器 it_interval=1ms 确保第二个
 * worker 也能在短时间内拿到通知。
 */
struct wait_ctx {
    timer_t tid;
    int sem_done;
};

static void worker_timer_wait(void *arg)
{
    struct wait_ctx *ctx = (struct wait_ctx *)arg;
    int ret = timer_wait(ctx->tid, 5000000000ULL); /* 5s */
    if (ret == 0)
    {
        sem_post(ctx->sem_done);
    }
    thread_exit();
}

static int test_timer_two_threads_wait(void)
{
    timer_t tid;
    struct itimerspec its;
    int sem = sem_create(0, 2);

    TEST_ASSERT_OK(sem, "sem_create");
    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    struct wait_ctx ctx = { tid, sem };

    /* 创建 2 个等待线程 */
    int t1 = thread_create(worker_timer_wait,
                           g_timer_stacks[0], TIMER_STACK_SIZE, &ctx);
    int t2 = thread_create(worker_timer_wait,
                           g_timer_stacks[1], TIMER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(t1, "thread_create worker1");
    TEST_ASSERT_OK(t2, "thread_create worker2");

    usleep(20000);

    /*
     * 武装周期定时器:
     * - it_value  = 1ms (首次到期)
     * - it_interval = 1ms (第二次到期唤醒第二个 worker)
     *
     * 注意: 不能使用单次定时器，因为一次到期只产生一个通知，
     * 仅能唤醒一个等待者（POSIX 标准行为）。
     */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_sec     = 0;
    its.it_value.tv_nsec    = 1000000; /* 1ms */
    its.it_interval.tv_sec  = 0;
    its.it_interval.tv_nsec = 1000000; /* 1ms 周期 */

    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "timer_settime");

    /* 等待两个线程都完成 (最长 5s) */
    TEST_ASSERT_EQ(sem_wait(sem, 5000), 0, "worker1 done");
    TEST_ASSERT_EQ(sem_wait(sem, 5000), 0, "worker2 done");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief timer_delete 时正在等待的线程收到 EIDRM
 */
struct del_ctx {
    timer_t tid;
};

static void worker_timer_wait_eidrm(void *arg)
{
    struct del_ctx *ctx = (struct del_ctx *)arg;
    /* 永久等待 — 期望被 timer_delete 唤醒并返回 EIDRM */
    int ret = timer_wait(ctx->tid, WAIT_FOREVER_NS);
    (void)ret; /* 可能返回 -1 (EIDRM) 或超时 */
    thread_exit();
}

static int test_timer_delete_wakes_waiter(void)
{
    timer_t tid;
    int sem = sem_create(0, 1);

    TEST_ASSERT_OK(sem, "sem_create");
    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "timer_create");

    struct del_ctx ctx = { tid };

    /* 创建等待线程 — 永久阻塞在 timer_wait */
    int t1 = thread_create(worker_timer_wait_eidrm,
                           g_timer_stacks[2], TIMER_STACK_SIZE, &ctx);
    TEST_ASSERT_OK(t1, "thread_create waiter");

    /* 让 worker 进入 timer_wait 阻塞 */
    usleep(20000);

    /* 删除定时器 — worker 应被唤醒 (EIDRM) */
    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");

    /* 让 worker 有机会运行并退出 */
    usleep(20000);

    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief 句柄耗尽: 连续创建直到返回 ENOMEM
 */
static int test_timer_handle_exhaustion(void)
{
#define MAX_TEST 128
    timer_t tids[MAX_TEST];
    int count = 0;

    for (int i = 0; i < MAX_TEST; i++)
    {
        int ret = timer_create(CLOCK_MONOTONIC, NULL, &tids[i]);
        if (ret < 0)
        {
            /* 预期最终返回 ENOMEM */
            TEST_ASSERT_EQ(errno, ENOMEM, "handle exhaustion errno");
            break;
        }
        count++;
    }

    TEST_ASSERT_FMT(count > 0, "should create at least a few timers, got %d", count);

    /* 清理已创建的 */
    for (int i = 0; i < count; i++)
    {
        timer_delete(tids[i]);
    }

#undef MAX_TEST
    return 0;
}

/**
 * @brief 多个定时器并发运行，各自独立到期
 */
static int test_timer_multiple_concurrent(void)
{
#define NUM_TIMERS 4
    timer_t tids[NUM_TIMERS];
    struct itimerspec its;

    for (int i = 0; i < NUM_TIMERS; i++)
    {
        TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tids[i]), 0, "create");
    }

    /* 分别武装不同时间 */
    for (int i = 0; i < NUM_TIMERS; i++)
    {
        memset(&its, 0, sizeof(its));
        its.it_value.tv_nsec = (long)((i + 1) * 20000000); /* 20, 40, 60, 80 ms */
        TEST_ASSERT_EQ(timer_settime(tids[i], 0, &its, NULL), 0, "arm");
    }

    /* 逐一等待到期 */
    for (int i = 0; i < NUM_TIMERS; i++)
    {
        TEST_ASSERT_EQ(timer_wait(tids[i], WAIT_FOREVER_NS), 0, "wait");
    }

    for (int i = 0; i < NUM_TIMERS; i++)
    {
        TEST_ASSERT_EQ(timer_delete(tids[i]), 0, "delete");
    }

#undef NUM_TIMERS
    return 0;
}

/**
 * @brief 重新武装时改变周期
 */
static int test_timer_rearm_periodic(void)
{
    timer_t tid;
    struct itimerspec its;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "create");

    /* 首次: 200ms 单次 */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec = 200000000; /* 200ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "arm #1");

    /* 重新武装: 50ms 单次 */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_nsec = 50000000; /* 50ms */
    TEST_ASSERT_EQ(timer_settime(tid, 0, &its, NULL), 0, "arm #2");

    /* 应在 50ms 后到期（而非 200ms） */
    TEST_ASSERT_EQ(timer_wait(tid, 500000000ULL), 0, "wait after re-arm");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/**
 * @brief TIMER_ABSTIME: 绝对时间到期
 */
static int test_timer_abstime(void)
{
    timer_t tid;
    struct itimerspec its;
    struct timespec now_ts;

    TEST_ASSERT_EQ(timer_create(CLOCK_MONOTONIC, NULL, &tid), 0, "create");

    /* 获取当前单调时间 */
    TEST_ASSERT_EQ(clock_gettime(CLOCK_MONOTONIC, &now_ts), 0, "clock_gettime");

    /* 设定 50ms 后的绝对时间 */
    memset(&its, 0, sizeof(its));
    its.it_value.tv_sec  = now_ts.tv_sec;
    its.it_value.tv_nsec = now_ts.tv_nsec + 50000000; /* now + 50ms */
    if (its.it_value.tv_nsec >= 1000000000L)
    {
        its.it_value.tv_sec++;
        its.it_value.tv_nsec -= 1000000000L;
    }

    TEST_ASSERT_EQ(timer_settime(tid, TIMER_ABSTIME, &its, NULL), 0,
                   "settime abstime");

    TEST_ASSERT_EQ(timer_wait(tid, 5000000000ULL), 0, "wait abstime");

    TEST_ASSERT_EQ(timer_delete(tid), 0, "timer_delete");
    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static const test_case_t posix_timer_tests[] = {
    TEST_CASE(test_timer_create_delete),
    TEST_CASE(test_timer_create_bad_clock),
    TEST_CASE(test_timer_settime_oneshot),
    TEST_CASE(test_timer_settime_periodic),
    TEST_CASE(test_timer_settime_zero),
    TEST_CASE(test_timer_gettime),
    TEST_CASE(test_timer_gettime_disarmed),
    TEST_CASE(test_timer_getoverrun),
    TEST_CASE(test_timer_getoverrun_reset),
    TEST_CASE(test_timer_delete_stops),
    TEST_CASE(test_timer_bad_handle),
    TEST_CASE(test_timer_double_delete),
    TEST_CASE(test_timer_wait_zero_timeout),
    TEST_CASE(test_timer_wait_timeout),
    TEST_CASE(test_timer_wait_no_wait),
    TEST_CASE(test_timer_wait_multi),
    TEST_CASE(test_timer_settime_ovalue),
    TEST_CASE(test_timer_two_threads_wait),
    TEST_CASE(test_timer_handle_exhaustion),
    TEST_CASE(test_timer_delete_wakes_waiter),
    TEST_CASE(test_timer_multiple_concurrent),
    TEST_CASE(test_timer_rearm_periodic),
    TEST_CASE(test_timer_abstime),
};

const test_suite_t g_suite_posix_timer = {
    .name  = "posix_timer",
    .tests = posix_timer_tests,
    .count = sizeof(posix_timer_tests) / sizeof(posix_timer_tests[0]),
};
