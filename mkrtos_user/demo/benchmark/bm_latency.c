/**
 * @file bm_latency.c
 * @brief 实时性微基准测试 — syscall 开销、信号量、互斥锁、消息队列延迟
 */

#include <stdio.h>
#include <unistd.h>
#include <sync.h>
#include <time.h>
#include <errno.h>

#include "bm_fw.h"

/* ================================================================
 * 1. clock_gettime syscall 开销
 * ================================================================ */

static void bm_latency_clock_gettime(void)
{
    struct timespec ts;
    int n = 10000;

    bm_print_sep("Latency: clock_gettime syscall overhead");

    /* 预热 */
    for (int i = 0; i < BM_WARMUP_ITERS; i++)
        clock_gettime(CLOCK_MONOTONIC, &ts);

    /* 正式测量 */
    long long t0 = bm_now_ns();
    for (int i = 0; i < n; i++)
        clock_gettime(CLOCK_MONOTONIC, &ts);
    long long t1 = bm_now_ns();

    bm_print_latency("clock_gettime(CLOCK_MONOTONIC)",
                     t1 - t0, n);
}

/* ================================================================
 * 2. 信号量 post/wait 往返 (单线程, non-blocking)
 * ================================================================ */

static void bm_latency_sem_rtt(void)
{
    int sem = sem_create(0, 100);
    if (sem < 0)
    {
        printf("  [SKIP] sem_create failed\n");
        return;
    }

    bm_print_sep("Latency: Semaphore post/wait RTT (single-thread)");

    int n = 10000;

    /* 预热 */
    for (int i = 0; i < BM_WARMUP_ITERS; i++)
    {
        sem_post(sem);
        sem_wait(sem, 0);
    }

    /* 正式测量 */
    long long t0 = bm_now_ns();
    for (int i = 0; i < n; i++)
    {
        sem_post(sem);
        sem_wait(sem, 0);
    }
    long long t1 = bm_now_ns();

    bm_print_latency("sem_post + sem_wait RTT", t1 - t0, n);

    sem_destroy(sem);
}

/* ================================================================
 * 3. 互斥锁 lock/unlock 往返 (单线程, 无竞争)
 * ================================================================ */

static void bm_latency_mutex_rtt(void)
{
    int mtx = mutex_create();
    if (mtx < 0)
    {
        printf("  [SKIP] mutex_create failed\n");
        return;
    }

    bm_print_sep("Latency: Mutex lock/unlock RTT (uncontended)");

    int n = 10000;

    /* 预热 */
    for (int i = 0; i < BM_WARMUP_ITERS; i++)
    {
        mutex_lock(mtx, WAIT_FOREVER);
        mutex_unlock(mtx);
    }

    /* 正式测量 */
    long long t0 = bm_now_ns();
    for (int i = 0; i < n; i++)
    {
        mutex_lock(mtx, WAIT_FOREVER);
        mutex_unlock(mtx);
    }
    long long t1 = bm_now_ns();

    bm_print_latency("mutex_lock + mutex_unlock RTT", t1 - t0, n);

    mutex_destroy(mtx);
}

/* ================================================================
 * 4. 消息队列 send/recv 往返 (单线程, non-blocking)
 * ================================================================ */

static void bm_latency_mq_rtt(void)
{
    /* 64 字节消息 */
    char buf[64];
    for (int i = 0; i < 64; i++)
        buf[i] = (char)(i & 0xFF);

    int mq = mq_create_named("bm_mq_lat", 4, 64);
    if (mq < 0)
    {
        printf("  [SKIP] mq_create_named failed\n");
        return;
    }

    bm_print_sep("Latency: Message Queue send/recv RTT (64B msg)");

    int n = 10000;

    /* 预热 */
    for (int i = 0; i < BM_WARMUP_ITERS; i++)
    {
        mq_send(mq, buf, 0);
        mq_recv(mq, buf, 0);
    }

    /* 正式测量 */
    long long t0 = bm_now_ns();
    for (int i = 0; i < n; i++)
    {
        mq_send(mq, buf, 0);
        mq_recv(mq, buf, 0);
    }
    long long t1 = bm_now_ns();

    bm_print_latency("mq_send + mq_recv RTT (64B)", t1 - t0, n);

    sync_close(mq);
}

/* ================================================================
 * 套件入口
 * ================================================================ */

void bm_latency_run_all(void)
{
    printf("\n  --- System Call / Sync Latency ---\n");

    bm_latency_clock_gettime();
    usleep(50000);

    bm_latency_sem_rtt();
    usleep(50000);

    bm_latency_mutex_rtt();
    usleep(50000);

    bm_latency_mq_rtt();
}
