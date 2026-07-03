/**
 * @file bm_memory.c
 * @brief 内存分配器基准测试 — malloc/free 不同块大小延迟
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "bm_fw.h"

/** 每种块大小的迭代次数 */
#define MALLOC_ITERS 5000

/** 测试的块大小数组 */
static const int g_malloc_sizes[] = { 16, 64, 256, 1024, 4096 };
static const int g_malloc_count  = sizeof(g_malloc_sizes) / sizeof(g_malloc_sizes[0]);

/* ================================================================
 * malloc/free 延迟 (按块大小)
 * ================================================================ */

static void bm_memory_malloc_free(void)
{
    bm_print_sep("Memory: malloc/free Latency");

    for (int s = 0; s < g_malloc_count; s++)
    {
        int size = g_malloc_sizes[s];
        int n = MALLOC_ITERS;

        /* 预热 */
        for (int i = 0; i < BM_WARMUP_ITERS; i++)
        {
            void *p = malloc(size);
            if (p) free(p);
        }

        /* 正式测量 */
        int failures = 0;
        long long t0 = bm_now_ns();
        for (int i = 0; i < n; i++)
        {
            void *p = malloc(size);
            if (p)
                free(p);
            else
                failures++;
        }
        long long t1 = bm_now_ns();

        char label[48];
        (void)snprintf(label, sizeof(label),
                       "malloc/free (%d bytes)", size);
        bm_print_latency(label, t1 - t0, n);

        if (failures > 0)
            printf("    [!] %d/%d malloc failed\n", failures, n);
    }
}

/* ================================================================
 * 套件入口
 * ================================================================ */

void bm_memory_run_all(void)
{
    bm_memory_malloc_free();
}
