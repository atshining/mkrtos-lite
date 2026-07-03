/**
 * @file bm_timer.c
 * @brief POSIX 定时器精度测试 — 测量 timer 到期时间与 CLOCK_MONOTONIC 的偏移
 *
 * 每次测试: 记录 arm 前时间 → 设置单次定时器 → 阻塞等待到期 → 记录到期时间。
 * 偏移 = (实际耗时 - 预期周期)，多次迭代取 avg/min/max。
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>

#include "bm_fw.h"

/** 每种周期重复次数 */
#define TIMER_REPEAT 20

/** 测试的定时器周期 */
static const long long g_periods_ns[] = {
     10000000LL,    /*  10 ms */
     50000000LL,    /*  50 ms */
    100000000LL,    /* 100 ms */
    500000000LL,    /* 500 ms */
   1000000000LL,    /*   1 s  */
};
static const int g_period_count = sizeof(g_periods_ns) / sizeof(g_periods_ns[0]);

/* ================================================================
 * timer 精度测试
 * ================================================================ */

static void bm_timer_oneshot(void)
{
    timer_t tmr;
    if (timer_create(CLOCK_MONOTONIC, NULL, &tmr) < 0)
    {
        printf("  [SKIP] timer_create failed, errno=%d\n", errno);
        return;
    }

    for (int p = 0; p < g_period_count; p++)
    {
        long long period_ns = g_periods_ns[p];
        long long period_ms = period_ns / 1000000LL;
        int n = TIMER_REPEAT;

        long long total_off_ns = 0;
        long long min_off_ns = 0x7FFFFFFFFFFFFFFFLL;
        long long max_off_ns = -0x7FFFFFFFFFFFFFFFLL;
        int ok = 0;

        /* 单次定时器规格 */
        struct itimerspec its;
        its.it_value.tv_sec     = (long)(period_ns / 1000000000LL);
        its.it_value.tv_nsec    = (long)(period_ns % 1000000000LL);
        its.it_interval.tv_sec  = 0;
        its.it_interval.tv_nsec = 0;

        for (int i = 0; i < n; i++)
        {
            long long t0 = bm_now_ns();
            timer_settime(tmr, 0, &its, NULL);

            /* 等待到期，超时 = 预期 + 1s 余量 */
            unsigned long long wto = (unsigned long long)period_ns
                                   + 1000000000ULL;
            if (timer_wait(tmr, wto) < 0)
                continue;

            long long t1    = bm_now_ns();
            long long off   = (t1 - t0) - period_ns;

            total_off_ns += off;
            if (off < min_off_ns) min_off_ns = off;
            if (off > max_off_ns) max_off_ns = off;
            ok++;
        }

        if (ok > 0)
        {
            long long avg_off_ns = total_off_ns / ok;

            char ms_buf[24], min_buf[24], avg_buf[24], max_buf[24];
            bm_ll_to_str(period_ms,   ms_buf, sizeof(ms_buf));
            bm_ll_to_str(min_off_ns,  min_buf, sizeof(min_buf));
            bm_ll_to_str(avg_off_ns,  avg_buf, sizeof(avg_buf));
            bm_ll_to_str(max_off_ns,  max_buf, sizeof(max_buf));

            printf("  One-shot %4s ms (%2d runs): "
                   "avg=%s ns, min=%s, max=%s\n",
                   ms_buf, ok, avg_buf, min_buf, max_buf);
        }
        else
        {
            char ms_buf[24];
            bm_ll_to_str(period_ms, ms_buf, sizeof(ms_buf));
            printf("  One-shot %4s ms: [FAIL] all timed out\n", ms_buf);
        }
    }

    timer_delete(tmr);
}

/* ================================================================
 * 套件入口
 * ================================================================ */

void bm_timer_run_all(void)
{
    bm_print_sep("POSIX Timer Accuracy (vs CLOCK_MONOTONIC)");

    bm_timer_oneshot();
}
