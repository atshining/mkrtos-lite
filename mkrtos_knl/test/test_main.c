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
#if IS_ENABLED(CONFIG_VFS) && IS_ENABLED(CONFIG_VFS_LITTLEFS)
#include <vfs.h>
int mk_littlefs_destroy_mount(const char *path);
#endif
#if IS_ENABLED(CONFIG_DRV_RAMBLK)
void ramblk_reset(void);
#endif
/**
 * @brief 声明外部测试套件
 */
extern test_suite_t chardev_test_suite;
extern test_suite_t thread_test_suite;
extern test_suite_t task_test_suite;
extern test_suite_t memleak_test_suite;
extern test_suite_t mm_chain_test_suite;
extern test_suite_t mutex_test_suite;
extern test_suite_t semaphore_test_suite;
extern test_suite_t mq_test_suite;
extern test_suite_t condvar_test_suite;
extern test_suite_t rwlock_test_suite;
extern test_suite_t workqueue_test_suite;
extern test_suite_t timer_test_suite;
extern test_suite_t wait_test_suite;
extern test_suite_t mpu_mem_test_suite;
extern test_suite_t poll_test_suite;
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
#if IS_ENABLED(CONFIG_YMODEM)
extern test_suite_t g_suite_ymodem_crc;
extern test_suite_t g_suite_ymodem_pac;
extern test_suite_t g_suite_ymodem_rx;
extern test_suite_t g_suite_ymodem_tx;
#endif
#if IS_ENABLED(CONFIG_SPI)
extern test_suite_t spi_test_suite;
#endif
#if IS_ENABLED(CONFIG_GPIO)
extern test_suite_t gpio_test_suite;
#endif
extern test_suite_t hardtree_test_suite;
#if IS_ENABLED(CONFIG_DISP)
extern test_suite_t disp_test_suite;
#endif
#if IS_ENABLED(CONFIG_I2C)
extern test_suite_t i2c_test_suite;
#endif
#if IS_ENABLED(CONFIG_INPUT)
extern test_suite_t input_test_suite;
#endif
#if IS_ENABLED(CONFIG_INPUT) && IS_ENABLED(CONFIG_DISP)
extern test_suite_t touch_draw_test_suite;
#endif
#if IS_ENABLED(CONFIG_DRV_W25QXX)
extern test_suite_t w25qxx_test_suite;
#endif
#if IS_ENABLED(CONFIG_RTC)
extern test_suite_t rtc_test_suite;
#endif
extern test_suite_t posix_timer_test_suite;
extern test_suite_t shm_test_suite;
#if IS_ENABLED(CONFIG_KLOG)
extern test_suite_t klog_test_suite;
#endif
#if IS_ENABLED(CONFIG_UART)
extern test_suite_t uart_test_suite;
#endif
#if IS_ENABLED(CONFIG_SIGNAL)
extern test_suite_t signal_test_suite;
#endif
#if IS_ENABLED(CONFIG_NETWORK)
extern test_suite_t net_test_suite;
#endif
extern test_suite_t chardev_open_count_test_suite;
#if IS_ENABLED(CONFIG_VFS)
extern test_suite_t vfs_ref_test_suite;
#endif


/**
 * @brief 已注册的测试套件列表
 */
static const test_suite_t *test_suites[] = {
    &memleak_test_suite,
    &mpu_mem_test_suite,
    &chardev_test_suite,
    &chardev_open_count_test_suite,
    &thread_test_suite,
    &task_test_suite,
    &mm_chain_test_suite,
    &timer_test_suite,
    &posix_timer_test_suite,
    &shm_test_suite,
    &wait_test_suite,
    &poll_test_suite,
    &mutex_test_suite,
    &semaphore_test_suite,
    &mq_test_suite,
    &condvar_test_suite,
    &rwlock_test_suite,
    &workqueue_test_suite,
#if IS_ENABLED(CONFIG_KLOG)
        &klog_test_suite,
#endif
#if IS_ENABLED(CONFIG_UART)
        &uart_test_suite,
#endif
#if IS_ENABLED(CONFIG_VFS)
        &vfs_test_suite,
        &vfs_ref_test_suite,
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
#if IS_ENABLED(CONFIG_YMODEM)
        &g_suite_ymodem_crc,
        &g_suite_ymodem_pac,
        &g_suite_ymodem_rx,
        &g_suite_ymodem_tx,
#endif
#if IS_ENABLED(CONFIG_SPI)
        &spi_test_suite,
#endif
#if IS_ENABLED(CONFIG_GPIO)
        &gpio_test_suite,
#endif
        &hardtree_test_suite,
#if IS_ENABLED(CONFIG_DISP)
        &disp_test_suite,
#endif
#if IS_ENABLED(CONFIG_I2C)
        &i2c_test_suite,
#endif
#if IS_ENABLED(CONFIG_INPUT)
        &input_test_suite,
#endif
#if IS_ENABLED(CONFIG_INPUT) && IS_ENABLED(CONFIG_DISP)
        &touch_draw_test_suite,
#endif
#if IS_ENABLED(CONFIG_DRV_W25QXX)
        &w25qxx_test_suite,
#endif
#if IS_ENABLED(CONFIG_RTC)
        &rtc_test_suite,
#endif
#if IS_ENABLED(CONFIG_SIGNAL)
        &signal_test_suite,
#endif
#if IS_ENABLED(CONFIG_NETWORK)
        &net_test_suite,
#endif
};

/**
 * @brief 运行单个测试套件，返回通过/失败数
 */
static void run_suite(const test_suite_t *suite, int *out_passed, int *out_failed)
{
    int passed = 0;
    int failed = 0;

    mk_printkln("=== Test Suite: %s ===", suite->name);

    for (int i = 0; i < suite->count; i++)
    {
        test_case_t *tc = &suite->tests[i];
        mk_printk("  %s ... \n", tc->name);

        /*
         * 定时器测试套件隔离：每个测试用例可能使用栈上分配的 mk_timer_t，
         * 若 TEST_ASSERT 失败提前返回或测试自身未正确清理，定时器的
         * mk_slist_head_t node 将残留在全局 timer_list 中成为悬垂指针。
         * 后续 mk_schedule_timeout / timer_insert_sorted 遍历链表时，
         * 跟随已释放栈内存中的指针可能触发非 8 字节对齐的 LDRD 指令
         * → UsageFault。
         *
         * 在每次测试前强制清空整个定时器链表，确保各用例互不干扰。
         * mk_schedule_timeout(10) 已在上次循环末尾完成并唤醒当前线程，
         * 此处重置不会影响正常调度。
         */
        if (suite == &timer_test_suite || suite == &posix_timer_test_suite)
        {
            mk_timer_subsys_reset();
            mk_time_reset_ns();
        }

        int ret = tc->func();
        if (ret == 0)
        {
            mk_printkln("PASS");
            passed++;
        }
        else
        {
            mk_printkln("FAIL");
            failed++;
        }
        // mk_printkln("++++");
        mk_schedule_timeout(10);
        // mk_printkln("----");
    }

    mk_printkln("  Result: %d passed, %d failed\n", passed, failed);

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

    mk_printkln("========================================");
    mk_printkln("  MKRTOS Kernel Test Runner");
    mk_printkln("========================================");
    mk_printkln("");

    for (int i = 0; i < suite_count; i++)
    {
        run_suite(test_suites[i], &total_passed, &total_failed);

        /*
         * timer 测试套件使用 mk_time_advance_to 大幅推进 g_time_ns，
         * 并可能残留周期性定时器。在此之后重置定时器子系统和时间基准，
         * 确保后续测试的计时精度。
         */
        if (test_suites[i] == &timer_test_suite)
        {
            mk_timer_subsys_reset();
            mk_time_reset_ns();
#if IS_ENABLED(CONFIG_DRV_GT911) && !IS_ENABLED(CONFIG_DRV_GT911_INTERRUPT)
            extern void gt911_poll_timer_restart(void);
            gt911_poll_timer_restart();
#endif
        }

        /*
         * littlefs 测试套件会触发 ramblk 驱动按需扩展缓冲区
         * (ramblk_grow)，该缓冲区只增不减。测试完成后：
         * 1. 卸载 /data → 释放 littlefs 内部资源
         * 2. 重置 ramblk → 回收块设备缓冲区
         * 3. 重新挂载 /data → 确保再次运行测试可用
         */
#if IS_ENABLED(CONFIG_VFS) && IS_ENABLED(CONFIG_VFS_LITTLEFS) && IS_ENABLED(CONFIG_DRV_RAMBLK)
        if (test_suites[i] == &littlefs_test_suite)
        {
            mk_littlefs_destroy_mount("/data");
            ramblk_reset();
            mk_vfs_mkdir("/data");
            mk_vfs_mount_ext("/data", "littlefs", "ram0", 0);
        }
#endif
    }

    mk_printkln("========================================");
    mk_printkln("  All tests done.");
    mk_printkln("  Total: %d passed, %d failed, %d suites",
             total_passed, total_failed, suite_count);
    mk_printkln("========================================");
}

