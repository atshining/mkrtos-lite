/**
 * @file bm_compute.c
 * @brief CPU 计算能力基准测试 — Fibonacci、素数筛、整数运算
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "bm_fw.h"

/* ================================================================
 * 1. 递归 Fibonacci
 * ================================================================ */

static int fib(int n)
{
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}

static void bm_compute_fib(void)
{
    bm_print_sep("Compute: Recursive fib(24)");
    int n = 100;

    /* 预热 */
    volatile int warm = fib(24);
    (void)warm;

    /* 正式测量 */
    long long t0 = bm_now_ns();
    long long sum = 0;
    for (int i = 0; i < n; i++)
        sum += fib(24);
    long long t1 = bm_now_ns();

    long long avg = (t1 - t0) / n;
    {
        char check_buf[24];
        bm_ll_to_str(sum / n, check_buf, sizeof(check_buf));
        printf("  fib(24) result check: %s (expected 987)\n",
               check_buf);
    }
    bm_print_latency("fib(24) per call", t1 - t0, n);

    (void)sum;
}

/* ================================================================
 * 2. 素数筛 (trial division)
 * ================================================================ */

static int count_primes_under(int limit)
{
    int count = 0;
    for (int n = 2; n < limit; n++)
    {
        int is_prime = 1;
        for (int d = 2; d * d <= n; d++)
        {
            if (n % d == 0)
            {
                is_prime = 0;
                break;
            }
        }
        if (is_prime) count++;
    }
    return count;
}

static void bm_compute_primes(void)
{
    bm_print_sep("Compute: Prime Sieve (<5000)");
    int n = 50;

    /* 预热 */
    volatile int warm = count_primes_under(5000);
    (void)warm;

    /* 正式测量 */
    long long t0 = bm_now_ns();
    int total_primes = 0;
    for (int i = 0; i < n; i++)
        total_primes += count_primes_under(5000);
    long long t1 = bm_now_ns();

    printf("  prime count (<5000): %d (expected 669)\n",
           total_primes / n);
    bm_print_latency("primes < 5000 per run", t1 - t0, n);

    (void)total_primes;
}

/* ================================================================
 * 3. 整数运算吞吐
 * ================================================================ */

static void bm_compute_arith(void)
{
    bm_print_sep("Compute: Integer Arithmetic (Dhrystone-like)");

    int n = 1000000;

    /* 预热 */
    {
        volatile int a = 1, b = 2, c = 3, d = 0;
        for (int i = 0; i < BM_WARMUP_ITERS; i++)
        {
            d += a * b + c; a++; b--; c += 2;
        }
        (void)d;
    }

    /* 正式测量 */
    int a = 1, b = 2, c = 3, d = 0;
    long long t0 = bm_now_ns();
    for (int i = 0; i < n; i++)
    {
        d += a * b + c;
        a++;
        b--;
        c += 2;
    }
    long long t1 = bm_now_ns();
    (void)d;

    long long ops_per_s;
    if (t1 - t0 > 0)
        ops_per_s = (long long)n * 1000000000LL / (t1 - t0);
    else
        ops_per_s = 0;

    {
        char ops_buf[24];
        bm_ll_to_str(ops_per_s, ops_buf, sizeof(ops_buf));
        printf("  %-36s %6s ops/s  (%d ops)\n",
               "Integer multiply-add loop", ops_buf, n);
    }
}

/* ================================================================
 * 套件入口
 * ================================================================ */

void bm_compute_run_all(void)
{
    bm_print_sep("CPU Compute Benchmarks");

    bm_compute_fib();
    usleep(50000);

    bm_compute_primes();
    usleep(50000);

    bm_compute_arith();
}
