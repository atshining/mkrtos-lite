/**
 * @file bm_thread.c
 * @brief 线程/调度基准测试 — 创建速率、ping-pong 上下文切换延迟
 *
 * 工作线程通过 struct arg 传递 sem handle (对齐 test_thread.c 已验证模式)。
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <sync.h>
#include <thread.h>
#include <time.h>
#include <errno.h>

#include "bm_fw.h"

/* 工作线程栈 */
#define WORKER_STACK_SIZE (1024 * 3)
#define PINGPONG_ROUNDS   1000

/* ---- ping-pong: 通过 arg 传递 (对齐 test_thread.c 模式) ---- */
struct pingpong_ctx {
    int ping_sem;
    int pong_sem;
    int rounds;
};

static char  g_pong_stack[4096] __attribute__((aligned(8)));

/* ---- 线程创建测试 ---- */
static char  g_spawn_stack[WORKER_STACK_SIZE] __attribute__((aligned(8)));

/* ================================================================
 * 1. 线程创建/销毁速率
 * ================================================================ */

static void worker_post_and_exit(void *arg)
{
    int sem = (int)(long)arg;
    sem_post(sem);
    thread_exit();
}

static void bm_thread_spawn(void)
{
    bm_print_sep("Thread: Create/Destroy Rate");

    int sem = sem_create(0, 200);
    if (sem < 0)
    {
        printf("  [SKIP] sem_create failed\n");
        return;
    }

    int n = 100;

    /* 预热 */
    for (int i = 0; i < 10; i++)
    {
        int tid = thread_create(worker_post_and_exit,
                                 g_spawn_stack, WORKER_STACK_SIZE,
                                 (void *)(long)sem);
        if (tid >= 0)
        {
            sem_wait(sem, 1000);
            usleep(5000);
        }
    }

    /* 正式测量 */
    int success = 0;
    long long t0 = bm_now_ns();
    for (int i = 0; i < n; i++)
    {
        int tid = thread_create(worker_post_and_exit,
                                 g_spawn_stack, WORKER_STACK_SIZE,
                                 (void *)(long)sem);
        if (tid >= 0)
        {
            sem_wait(sem, 1000);
            success++;
        }
        usleep(2000);
    }
    long long t1 = bm_now_ns();

    bm_print_rate("thread create+destroy", success, t1 - t0);

    if (success < n)
        printf("    [!] %d/%d threads created\n", success, n);

    sem_destroy(sem);
}

/* ================================================================
 * 2. Ping-pong 上下文切换延迟
 *
 * 主线程(ping) ↔ worker(pong) 通过一对信号量互相唤醒。
 * 通过 struct arg 传递 sem handle，每个往返含 2×post+2×wait+2×切换。
 * ================================================================ */

#define PINGPONG_TIMEOUT_MS 1000

static void pong_worker(void *arg)
{
    struct pingpong_ctx *ctx = (struct pingpong_ctx *)arg;
    int ping = ctx->ping_sem;
    int pong = ctx->pong_sem;
    int n    = ctx->rounds;

    for (int i = 0; i < n; i++)
    {
        sem_post(ping);
        if (sem_wait(pong, PINGPONG_TIMEOUT_MS) < 0)
            break;
    }
    thread_exit();
}

static void bm_thread_pingpong(void)
{
    bm_print_sep("Thread: Ping-Pong Context Switch");

    struct pingpong_ctx ctx;
    ctx.ping_sem = sem_create(0, 1);
    ctx.pong_sem = sem_create(0, 1);
    ctx.rounds   = PINGPONG_ROUNDS;

    if (ctx.ping_sem < 0 || ctx.pong_sem < 0)
    {
        printf("  [SKIP] sem_create failed\n");
        goto cleanup;
    }

    int tid = thread_create(pong_worker, g_pong_stack,
                             sizeof(g_pong_stack), &ctx);
    if (tid < 0)
    {
        printf("  [SKIP] thread_create failed\n");
        goto cleanup;
    }

    /* 等待 worker 就绪并完成首次 sem_post */
    usleep(100000);

    {
        int ping = ctx.ping_sem;
        int pong = ctx.pong_sem;
        int n    = ctx.rounds;
        int completed = 0;

        long long t0 = bm_now_ns();
        for (int i = 0; i < n; i++)
        {
            if (sem_wait(ping, PINGPONG_TIMEOUT_MS) < 0)
                break;
            sem_post(pong);
            completed++;
        }
        long long t1 = bm_now_ns();

        if (completed > 0)
        {
            long long per_rtt = (t1 - t0) / completed;
            char elapsed_buf[24], rtt_buf[24];
            bm_ll_to_str(t1 - t0, elapsed_buf, sizeof(elapsed_buf));
            bm_ll_to_str(per_rtt, rtt_buf, sizeof(rtt_buf));
            printf("  Ping-pong rounds:    %d\n", completed);
            printf("  Total elapsed:       %s ns\n", elapsed_buf);
            printf("  Per round-trip:      %s ns\n", rtt_buf);
            printf("  (2x sem_post + 2x sem_wait + 2x context switch)\n");
        }
        else
        {
            printf("  [FAIL] ping-pong timeout\n");
        }
    }

cleanup:
    if (ctx.ping_sem >= 0) sem_destroy(ctx.ping_sem);
    if (ctx.pong_sem >= 0) sem_destroy(ctx.pong_sem);

    usleep(100000);
}

/* ================================================================
 * 套件入口
 * ================================================================ */

void bm_thread_run_all(void)
{
    printf("\n  --- Thread / Scheduler Benchmarks ---\n");

    bm_thread_spawn();
    usleep(200000);

    bm_thread_pingpong();
    usleep(200000);
}
