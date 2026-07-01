/**
 * @file main.c
 * @brief 用户态测试运行器 (系统调用 + libc 函数)
 */

#include "test_fw.h"
#include <thread.h>
#include <unistd.h>

/* ================================================================
 * 外部测试套件声明
 * ================================================================ */

extern const test_suite_t g_suite_regs;
extern const test_suite_t g_suite_fs;
extern const test_suite_t g_suite_device;
extern const test_suite_t g_suite_boundary;
extern const test_suite_t g_suite_thread;
extern const test_suite_t g_suite_sync;
extern const test_suite_t g_suite_poll;

/* 显示设备测试 */
extern const test_suite_t g_suite_disp;

/* RTC 系统调用与时间库测试 */
extern const test_suite_t g_suite_rtc;

/* libc 函数测试套件 */
extern const test_suite_t g_suite_libc_string;
extern const test_suite_t g_suite_libc_ctype;
extern const test_suite_t g_suite_libc_stdlib;
extern const test_suite_t g_suite_libc_malloc;
extern const test_suite_t g_suite_libc_stdio;
extern const test_suite_t g_suite_libc_math;

/* POSIX 定时器测试套件 */
extern const test_suite_t g_suite_posix_timer;

/* 条件变量测试套件 */
extern const test_suite_t g_suite_condvar;

/* 读写锁测试套件 */
extern const test_suite_t g_suite_rwlock;

/* POSIX 共享内存测试套件 */
extern const test_suite_t g_suite_shm;

/* posix_spawn 测试套件 */
extern const test_suite_t g_suite_spawn;

/* uaccess 测试套件 */
extern const test_suite_t g_suite_uaccess;

/* pthread 测试套件 */
extern const test_suite_t g_suite_pthread;

/* POSIX 信号测试套件 */
extern const test_suite_t g_suite_signal;

/* FPU 上下文保存测试套件 (仅 FPU 使能时) */
#ifdef MKRTOS_USE_FPU
extern const test_suite_t g_suite_fpu;
#endif

/* ================================================================
 * 主入口
 * ================================================================ */

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    test_result_t total = {0, 0, 0};

    printf("Test runner called with %d arguments\n", argc);
    for (int i = 0; i < argc; i++)
    {
        printf("argv[%d] = %s\n", i, argv[i]);
    }

    printf("========================================\n");
    printf("  MKRTOS User-Mode Test Runner\n");
    printf("========================================\n\n");

    run_test_suite(&g_suite_pthread, &total);
    usleep(100000);

    run_test_suite(&g_suite_spawn, &total);
    usleep(50000);

    run_test_suite(&g_suite_regs, &total);
    usleep(50000);

#ifdef MKRTOS_USE_FPU
    run_test_suite(&g_suite_fpu, &total);
    usleep(100000);
#endif

    run_test_suite(&g_suite_fs, &total);
    usleep(50000);

    run_test_suite(&g_suite_device, &total);
    usleep(50000);

    run_test_suite(&g_suite_boundary, &total);
    usleep(50000);

    run_test_suite(&g_suite_thread, &total);
    usleep(100000);

    run_test_suite(&g_suite_sync, &total);
    usleep(50000);

    run_test_suite(&g_suite_condvar, &total);
    usleep(50000);

    run_test_suite(&g_suite_rwlock, &total);
    usleep(50000);

    run_test_suite(&g_suite_poll, &total);
    usleep(50000);

    run_test_suite(&g_suite_uaccess, &total);
    usleep(50000);

    run_test_suite(&g_suite_disp, &total);
    usleep(50000);

    run_test_suite(&g_suite_rtc, &total);
    usleep(50000);

    /* libc 函数测试 */
    run_test_suite(&g_suite_libc_string, &total);
    usleep(50000);

    run_test_suite(&g_suite_libc_ctype, &total);
    usleep(50000);

    run_test_suite(&g_suite_libc_stdlib, &total);
    usleep(50000);

    run_test_suite(&g_suite_libc_malloc, &total);
    usleep(50000);

    run_test_suite(&g_suite_libc_stdio, &total);
    usleep(50000);

    run_test_suite(&g_suite_libc_math, &total);
    usleep(50000);

    run_test_suite(&g_suite_posix_timer, &total);
    usleep(50000);

    run_test_suite(&g_suite_shm, &total);
    usleep(50000);

    run_test_suite(&g_suite_signal, &total);
    usleep(50000);

    /* 测试总结 */
    printf("========================================\n");
    printf("  Test Summary\n");
    printf("========================================\n");
    printf("  Suites:  %d\n", total.suites);
    printf("  Passed:  %d\n", total.passed);
    printf("  Failed:  %d\n", total.failed);
    printf("  Total:   %d\n", total.passed + total.failed);
    if (total.failed == 0)
        printf("  Status:  ALL PASSED\n");
    else
        printf("  Status:  %d FAILED\n", total.failed);
    printf("========================================\n\n");

    /* 让出 CPU 确保所有 zombie 被回收 */
    usleep(200000);

    // *(int *)(-1) = 0;  // 故意造空指针异常

    /* 主线程退出 → task 销毁 → usp_ram / task_t / MPU 等全部资源释放 */
    thread_exit();

    /* never reaches here */
    return 0;
}
