/**
 * @file test_syscall_device.c
 * @brief 字符设备 (/dev) 和 stat 系统调用测试
 *
 * 验证 /dev/uart0 设备的 open/write/stat/fstat。
 * fd 0/1/2 已由内核预打开为 stdin/stdout/stderr。
 */

#include "test_fw.h"
#include <string.h>

/* ---------- /dev/uart0 ---------- */

static int test_uart0_open(void)
{
    test_cleanup_fds();

    /* fd 0/1/2 已被预占用，新的 open 应从 3 开始 */
    int fd = open("/dev/uart0", O_RDWR);
    TEST_ASSERT_OK(fd, "open /dev/uart0");
    TEST_ASSERT_FMT(fd >= 3, "new fd should be >= 3, got %d", fd);
    close(fd);
    return 0;
}

static int test_uart0_write(void)
{
    test_cleanup_fds();

    int fd = open("/dev/uart0", O_RDWR);
    TEST_ASSERT_OK(fd, "open");

    const char *msg = "[UART test]\r\n";
    int ret = write(fd, msg, strlen(msg));
    TEST_ASSERT(ret >= 0, "write to uart0");
    close(fd);
    return 0;
}

static int test_uart0_stat(void)
{
    test_cleanup_fds();

    struct stat st;
    int ret = stat("/dev/uart0", &st);
    TEST_ASSERT_EQ(ret, 0, "stat /dev/uart0");
    TEST_ASSERT_FMT((st.st_mode & S_IFMT) == S_IFCHR,
                    "should be char device, st_mode=0x%x", st.st_mode);
    return 0;
}

static int test_uart0_fstat(void)
{
    test_cleanup_fds();

    int fd = open("/dev/uart0", O_RDWR);
    TEST_ASSERT_OK(fd, "open");

    struct stat st;
    int ret = fstat(fd, &st);
    TEST_ASSERT_EQ(ret, 0, "fstat /dev/uart0");
    TEST_ASSERT_FMT((st.st_mode & S_IFMT) == S_IFCHR,
                    "should be char device");
    close(fd);
    return 0;
}

/* ---------- /dev ---------- */

static int test_devfs_stat(void)
{
    test_cleanup_fds();

    struct stat st;
    int ret = stat("/dev", &st);
    TEST_ASSERT_EQ(ret, 0, "stat /dev");
    TEST_ASSERT_FMT((st.st_mode & S_IFMT) == S_IFDIR,
                    "/dev should be a directory");
    return 0;
}

static int test_dev_nonexistent(void)
{
    test_cleanup_fds();

    errno = 0;
    int fd = open("/dev/no_such_device_xyz", O_RDONLY);
    TEST_ASSERT(fd < 0, "open nonexistent device should fail");
    TEST_ASSERT(errno == ENOENT, "errno should be ENOENT");
    return 0;
}

/* ---------- stdout/stderr 验证 ---------- */

static int test_stdout_write(void)
{
    test_cleanup_fds();

    /* fd 1 = stdout，已预打开，直接写入 */
    const char *msg = "[stdout test]\r\n";
    int ret = write(1, msg, strlen(msg));
    TEST_ASSERT(ret >= 0, "write to stdout (fd 1)");
    return 0;
}

static int test_stderr_write(void)
{
    test_cleanup_fds();

    /* fd 2 = stderr */
    const char *msg = "[stderr test]\r\n";
    int ret = write(2, msg, strlen(msg));
    TEST_ASSERT(ret >= 0, "write to stderr (fd 2)");
    return 0;
}

static int test_stdin_exists(void)
{
    test_cleanup_fds();

    /* fd 0 = stdin，验证它是一个有效的 fd */
    struct stat st;
    int ret = fstat(0, &st);
    TEST_ASSERT_EQ(ret, 0, "fstat stdin (fd 0)");
    TEST_ASSERT_FMT((st.st_mode & S_IFMT) == S_IFCHR,
                    "stdin should be char device");
    return 0;
}

/* ---------- 套件 ---------- */

static const test_case_t s_tests_device[] = {
    TEST_CASE(test_uart0_open),
    TEST_CASE(test_uart0_write),
    TEST_CASE(test_uart0_stat),
    TEST_CASE(test_uart0_fstat),
    TEST_CASE(test_devfs_stat),
    TEST_CASE(test_dev_nonexistent),
    TEST_CASE(test_stdout_write),
    TEST_CASE(test_stderr_write),
    TEST_CASE(test_stdin_exists),
};

const test_suite_t g_suite_device = {
    .name  = "Device Syscalls",
    .tests = s_tests_device,
    .count = sizeof(s_tests_device) / sizeof(s_tests_device[0]),
};
