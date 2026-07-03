/**
 * @file main.c
 * @brief MKRTOS 性能基准测试运行器
 *
 * 依次运行各测试套件，输出格式化性能报告。
 * 使用 CLOCK_MONOTONIC 高精度时钟进行纳秒级计时。
 */

#include <stdio.h>
#include <unistd.h>
#include <thread.h>

#include "bm_fw.h"

/* 各测试套件入口 */
extern void bm_latency_run_all(void);
extern void bm_fs_run_all(void);
extern void bm_memory_run_all(void);
extern void bm_thread_run_all(void);
extern void bm_compute_run_all(void);
extern void bm_timer_run_all(void);

/* ================================================================
 * 主入口
 * ================================================================ */

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    printf("\n");
    printf("========================================\n");
    printf("  MKRTOS Benchmark Suite\n");
    printf("========================================\n");
    printf("  Heap:  40 KB\n");
    printf("  Stack:  8 KB\n");
    printf("  Clock: CLOCK_MONOTONIC (ns)\n");

    /* ---- 1. 实时性延迟 ---- */
    bm_latency_run_all();
    usleep(100000);

    /* ---- 2. 文件系统 ---- */
    bm_fs_run_all();
    usleep(100000);

    /* ---- 3. 内存分配 ---- */
    bm_memory_run_all();
    usleep(100000);

    /* ---- 4. 线程/调度 ---- */
    bm_thread_run_all();
    usleep(100000);

    /* ---- 5. POSIX 定时器精度 ---- */
    bm_timer_run_all();
    usleep(100000);

    /* ---- 6. 计算能力 ---- */
    bm_compute_run_all();

    printf("\n========================================\n");
    printf("  Benchmark Complete\n");
    printf("========================================\n\n");

    thread_exit();
    return 0;
}
