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

/* libc 函数测试套件 */
extern const test_suite_t g_suite_libc_string;
extern const test_suite_t g_suite_libc_ctype;
extern const test_suite_t g_suite_libc_stdlib;
extern const test_suite_t g_suite_libc_malloc;
extern const test_suite_t g_suite_libc_stdio;
extern const test_suite_t g_suite_libc_math;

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

    run_test_suite(&g_suite_regs, &total);
    sleep_ms(50);

    run_test_suite(&g_suite_fs, &total);
    sleep_ms(50);

    run_test_suite(&g_suite_device, &total);
    sleep_ms(50);

    run_test_suite(&g_suite_boundary, &total);
    sleep_ms(50);

    run_test_suite(&g_suite_thread, &total);
    sleep_ms(100);

    run_test_suite(&g_suite_sync, &total);
    sleep_ms(50);

    /* libc 函数测试 */
    run_test_suite(&g_suite_libc_string, &total);
    sleep_ms(50);

    run_test_suite(&g_suite_libc_ctype, &total);
    sleep_ms(50);

    run_test_suite(&g_suite_libc_stdlib, &total);
    sleep_ms(50);

    run_test_suite(&g_suite_libc_malloc, &total);
    sleep_ms(50);

    run_test_suite(&g_suite_libc_stdio, &total);
    sleep_ms(50);

    run_test_suite(&g_suite_libc_math, &total);
    sleep_ms(50);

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
    sleep_ms(200);

    /* 主线程退出 → task 销毁 → usp_ram / task_t / MPU 等全部资源释放 */
    thread_exit();

    /* never reaches here */
    return 0;
}
