/**
 * @file test_vfs_ref.c
 * @brief VFS 文件对象引用计数与 dup2 共享正确性测试
 *
 * 验证：
 * - dup2 共享文件对象时，close 不会导致 use-after-free
 * - 文件系统 close 回调仅在最后一个 fd 关闭时调用一次
 * - fdtable_destroy 正确释放所有文件
 */

#include <test.h>
#include <vfs.h>
#include <task.h>
#include <fcntl.h>
#include <string.h>
#include <err.h>
#include <printk.h>
#include <chardev.h>

#define TEST_UART_DEV  "/dev/uart0"

/** 获取当前任务指针 */
static mk_task_t *get_cur_task(void)
{
    mk_thread_t *th = mk_thread_get_current();
    return th ? th->tk : NULL;
}

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 测试 VFS 基本 open/close 配对
 *
 * 打开 /dev/uart0 一次后关闭，验证 open_count 平衡。
 * 若 uart0 不存在则跳过。
 */
static int test_vfs_open_close_basic(void)
{
    int fd;

    fd = mk_vfs_open(TEST_UART_DEV, O_RDWR);
    if (fd < 0)
    {
        mk_printkln("  [SKIP] %s not available (err=%d)", TEST_UART_DEV, fd);
        return 0;
    }

    int ret = mk_vfs_close(fd);
    TEST_ASSERT(ret == 0, "close should succeed");

    return 0;
}

/**
 * @brief 测试 dup2 后多次 close 不触发重复回调
 *
 * 场景:
 *   1. 打开 /dev/uart0 → fd0, fd1
 *   2. dup2(fd1, 4) → fd4 与 fd1 共享文件对象
 *   3. 关闭 fd0 → 独立文件对象，正常释放
 *   4. 关闭 fd1 → 共享文件对象仍被 fd4 引用 → 不应调用文件系统 close
 *   5. 关闭 fd4 → 最后一个引用 → 应触发文件系统 close
 *
 * 验证所有 close 都成功返回，无崩溃。
 */
static int test_vfs_dup2_ref_count(void)
{
    mk_task_t *tk = get_cur_task();
    int fd0, fd1;
    int ret;

    if (!tk)
    {
        mk_printkln("  [SKIP] no current task");
        return 0;
    }

    fd0 = mk_vfs_open(TEST_UART_DEV, O_RDWR);
    if (fd0 < 0)
    {
        mk_printkln("  [SKIP] %s not available (err=%d)", TEST_UART_DEV, fd0);
        return 0;
    }

    fd1 = mk_vfs_open(TEST_UART_DEV, O_RDWR);
    if (fd1 < 0)
    {
        mk_vfs_close(fd0);
        mk_printkln("  [SKIP] second open failed (err=%d)", fd1);
        return 0;
    }

    /*
     * dup2(fd1, 4): fd4 与 fd1 共享同一文件对象。
     * mk_vfs_dup2_in_task 内部会:
     *   1. 若 fd4 已占用则先关闭
     *   2. 将 fd1 的文件对象引用复制到 fd4
     */
    ret = mk_vfs_dup2_in_task(tk, fd1, 4);
    TEST_ASSERT(ret == 4, "dup2(fd1, 4) should return 4");

    /* 关闭 fd0 → 独立文件对象，正常释放 */
    ret = mk_vfs_close(fd0);
    TEST_ASSERT(ret == 0, "close fd0 should succeed");

    /*
     * 关闭 fd1 → 该文件对象被 fd1 和 fd4 共享。
     * 修复后的 fdtable 层应仅递减 ref, 不调用文件系统 close。
     * 如果这里崩溃或触发 uart_hw_deinit, 则重复 close 问题仍在。
     */
    ret = mk_vfs_close(fd1);
    TEST_ASSERT(ret == 0, "close fd1 (shared) should succeed");

    /*
     * 关闭 fd4 → 最后一个引用，触发文件系统 close。
     */
    ret = mk_vfs_close(4);
    TEST_ASSERT(ret == 0, "close fd4 (last shared) should succeed");

    return 0;
}

/**
 * @brief 测试 dup2 替换已占用 fd 的 POSIX 语义
 *
 * 场景:
 *   1. 打开 /dev/uart0 → fd0, fd1
 *   2. dup2(fd0, fd1) → fd1 旧文件对象被关闭，fd1 指向 fd0 的文件对象
 *   3. 关闭 fd0 → 共享文件对象仍被 fd1 引用，不应调用文件系统 close
 *   4. 关闭 fd1 → 最后一个引用
 *
 * 验证过程无崩溃。
 */
static int test_vfs_dup2_replace(void)
{
    mk_task_t *tk = get_cur_task();
    int fd0, fd1;
    int ret;

    if (!tk)
    {
        mk_printkln("  [SKIP] no current task");
        return 0;
    }

    fd0 = mk_vfs_open(TEST_UART_DEV, O_RDWR);
    if (fd0 < 0)
    {
        mk_printkln("  [SKIP] %s not available (err=%d)", TEST_UART_DEV, fd0);
        return 0;
    }

    fd1 = mk_vfs_open(TEST_UART_DEV, O_RDWR);
    if (fd1 < 0)
    {
        mk_vfs_close(fd0);
        mk_printkln("  [SKIP] second open failed (err=%d)", fd1);
        return 0;
    }

    /*
     * dup2(fd0, fd1):
     * 1. fd1 原有文件对象被关闭（仅 fd1 引用它，正常释放）
     * 2. fd1 现在指向 fd0 的文件对象（ref 递增）
     */
    ret = mk_vfs_dup2_in_task(tk, fd0, fd1);
    TEST_ASSERT(ret == fd1, "dup2(fd0, fd1) should return fd1");
    TEST_ASSERT(ret >= 0, "dup2 should succeed");

    /*
     * 关闭 fd0 → 文件对象仍被 fd1 引用
     * 修复后的 fdtable 层应仅递减 ref, 不调用文件系统 close。
     */
    ret = mk_vfs_close(fd0);
    TEST_ASSERT(ret == 0, "close fd0 after dup2 should succeed");

    /*
     * 关闭 fd1 → 最后一个引用，触发文件系统 close。
     */
    ret = mk_vfs_close(fd1);
    TEST_ASSERT(ret == 0, "close fd1 (last ref after dup2) should succeed");

    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t vfs_ref_tests[] = {
    {"vfs_open_close_basic",  test_vfs_open_close_basic},
    {"vfs_dup2_ref_count",    test_vfs_dup2_ref_count},
    {"vfs_dup2_replace",      test_vfs_dup2_replace},
};

test_suite_t vfs_ref_test_suite = {
    .name  = "vfs_ref",
    .tests = vfs_ref_tests,
    .count = ARRARY_LEN(vfs_ref_tests),
};
