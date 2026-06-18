/**
 * @file test_main.c
 * @author ATShining (1358745329@qq.com)
 * @brief 测试运行器 - 运行所有内核测试套件
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <test.h>
#include <auto_call.h>
#include <wait.h>
#include <timer.h>
/**
 * @brief 声明外部测试套件
 */
extern test_suite_t chardev_test_suite;
extern test_suite_t thread_test_suite;
extern test_suite_t mm_chain_test_suite;
extern test_suite_t mutex_test_suite;
extern test_suite_t semaphore_test_suite;
extern test_suite_t mq_test_suite;
extern test_suite_t workqueue_test_suite;
extern test_suite_t timer_test_suite;
extern test_suite_t wait_test_suite;
extern test_suite_t mpu_mem_test_suite;
#if IS_ENABLED(CONFIG_VFS)
extern test_suite_t vfs_test_suite;
#endif
#if IS_ENABLED(CONFIG_VFS_LITTLEFS)
extern test_suite_t littlefs_test_suite;
#endif
#if IS_ENABLED(CONFIG_BLKDEV)
extern test_suite_t blkdev_test_suite;
#endif
#if IS_ENABLED(CONFIG_VFS) && IS_ENABLED(CONFIG_BLKDEV) && IS_ENABLED(CONFIG_VFS_LITTLEFS)
extern test_suite_t mkfs_test_suite;
#endif
#if IS_ENABLED(CONFIG_VFS) && IS_ENABLED(CONFIG_BLKDEV) && IS_ENABLED(CONFIG_VFS_APPFS)
extern test_suite_t appfs_test_suite;
#endif

/**
 * @brief 已注册的测试套件列表
 */
static test_suite_t *test_suites[] = {
    &chardev_test_suite,
    &thread_test_suite,
    &mm_chain_test_suite,
    &timer_test_suite,
    &wait_test_suite,
    &mutex_test_suite,
    &semaphore_test_suite,
    &mq_test_suite,
    &workqueue_test_suite,
#if IS_ENABLED(CONFIG_VFS)
        &vfs_test_suite,
    #endif
#if IS_ENABLED(CONFIG_VFS_LITTLEFS)
        &littlefs_test_suite,
    #endif
#if IS_ENABLED(CONFIG_BLKDEV)
        &blkdev_test_suite,
    #endif
#if IS_ENABLED(CONFIG_VFS) && IS_ENABLED(CONFIG_BLKDEV) && IS_ENABLED(CONFIG_VFS_LITTLEFS)
        &mkfs_test_suite,
    #endif
#if IS_ENABLED(CONFIG_VFS) && IS_ENABLED(CONFIG_BLKDEV) && IS_ENABLED(CONFIG_VFS_APPFS)
        &appfs_test_suite,
    #endif
    &mpu_mem_test_suite,
};

/**
 * @brief 运行单个测试套件，返回通过/失败数
 */
static void run_suite(test_suite_t *suite, int *out_passed, int *out_failed)
{
    int passed = 0;
    int failed = 0;

    printkln("=== Test Suite: %s ===", suite->name);

    for (int i = 0; i < suite->count; i++)
    {
        test_case_t *tc = &suite->tests[i];
        printk("  %s ... \n", tc->name);

        int ret = tc->func();
        if (ret == 0)
        {
            printkln("PASS");
            passed++;
        }
        else
        {
            printkln("FAIL");
            failed++;
        }
        // printkln("++++");
        schedule_timeout(10);
        // printkln("----");
    }

    printkln("  Result: %d passed, %d failed\n", passed, failed);

    if (out_passed) *out_passed += passed;
    if (out_failed) *out_failed += failed;
}

/**
 * @brief 运行所有测试套件
 */
void run_all_tests(void)
{
    int suite_count = (int)ARRARY_LEN(test_suites);
    int total_passed = 0;
    int total_failed = 0;

    printkln("========================================");
    printkln("  MKRTOS Kernel Test Runner");
    printkln("========================================");
    printkln("");

    for (int i = 0; i < suite_count; i++)
    {
        run_suite(test_suites[i], &total_passed, &total_failed);

        /*
         * timer 测试套件使用 time_advance_to 大幅推进 g_time_ns，
         * 并可能残留周期性定时器。在此之后重置定时器子系统和时间基准，
         * 确保后续测试的计时精度。
         */
        if (test_suites[i] == &timer_test_suite)
        {
            timer_subsys_reset();
            time_reset_ns();
        }
    }

    printkln("========================================");
    printkln("  All tests done.");
    printkln("  Total: %d passed, %d failed, %d suites",
             total_passed, total_failed, suite_count);
    printkln("========================================");
}

