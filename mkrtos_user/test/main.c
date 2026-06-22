/**
 * @file main.c
 * @brief 用户态系统调用测试运行器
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

/* ================================================================
 * 主入口
 * ================================================================ */

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    // 打印入参
    printf("Test runner called with %d arguments\n", argc);
    for (int i = 0; i < argc; i++)
    {
        printf("argv[%d] = %s\n", i, argv[i]);
    }

    printf("========================================\n");
    printf("  MKRTOS User-Mode Syscall Test Runner\n");
    printf("========================================\n\n");

    run_test_suite(&g_suite_regs);
    sleep_ms(50);

    run_test_suite(&g_suite_fs);
    sleep_ms(50);

    run_test_suite(&g_suite_device);
    sleep_ms(50);

    run_test_suite(&g_suite_boundary);
    sleep_ms(50);

    run_test_suite(&g_suite_thread);
    sleep_ms(100); /* 线程测试后多给些时间回收僵尸 */

    run_test_suite(&g_suite_sync);

    printf("All tests done.\n");

    /* 让出 CPU 确保所有 zombie 被回收 */
    sleep_ms(200);

    /* 主线程退出 → task 销毁 → usp_ram / task_t / MPU 等全部资源释放 */
    thread_exit();

    /* never reaches here */
    return 0;
}
