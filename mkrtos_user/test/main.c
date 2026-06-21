/**
 * @file main.c
 * @brief 用户态系统调用测试运行器
 */

#include "test_fw.h"

/* ================================================================
 * 外部测试套件声明
 * ================================================================ */

extern const test_suite_t g_suite_regs;
extern const test_suite_t g_suite_fs;
extern const test_suite_t g_suite_device;
extern const test_suite_t g_suite_boundary;
extern const test_suite_t g_suite_sync;

/* ================================================================
 * 主入口
 * ================================================================ */

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    printf("========================================\n");
    printf("  MKRTOS User-Mode Syscall Test Runner\n");
    printf("========================================\n\n");

    run_test_suite(&g_suite_regs);
    run_test_suite(&g_suite_fs);
    run_test_suite(&g_suite_device);
    run_test_suite(&g_suite_boundary);
    run_test_suite(&g_suite_sync);

    printf("All tests done.\n");

    while (1)
        ;
    return 0;
}
