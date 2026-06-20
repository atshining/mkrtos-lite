/**
 * @file test_syscall_boundary.c
 * @brief 系统调用边界条件测试
 *
 * 测试非法参数、FD 耗尽、错误码等边界情况。
 */

#include "test_fw.h"
#include <string.h>
#include <syscall.h>

#define TFILE "/_b_tfile.txt"
#define TDIR  "/_b_tdir"

/* ---------- 辅助 ---------- */

static void cleanup(void)
{
    test_cleanup_fds();
    unlink(TFILE);
    rmdir(TDIR);
}

/* ---------- open 边界 ---------- */

static int test_open_null_path(void)
{
    cleanup();
    errno = 0;
    int fd = open(NULL, O_RDONLY);
    TEST_ASSERT(fd < 0, "open(NULL) should fail");
    TEST_ASSERT(errno == EFAULT || errno == EINVAL,
                "errno should be EFAULT or EINVAL");
    return 0;
}

static int test_open_empty_path(void)
{
    cleanup();
    errno = 0;
    int fd = open("", O_RDONLY);
    TEST_ASSERT(fd < 0, "open(\"\") should fail");
    return 0;
}

/* ---------- close 边界 ---------- */

static int test_close_bad_fd(void)
{
    cleanup();
    int ret = close(-1);
    TEST_ASSERT(ret < 0, "close(-1) should fail");
    TEST_ASSERT(errno == EBADF, "errno should be EBADF");
    return 0;
}

static int test_double_close(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create");

    int ret = close(fd);
    TEST_ASSERT_EQ(ret, 0, "first close");

    /* 第二次 close 应失败 */
    errno = 0;
    ret = close(fd);
    TEST_ASSERT(ret < 0, "double close should fail");
    TEST_ASSERT(errno == EBADF, "errno should be EBADF");

    unlink(TFILE);
    return 0;
}

/* ---------- read 边界 ---------- */

static int test_read_bad_fd(void)
{
    cleanup();
    char buf[16];
    errno = 0;
    int ret = read(-1, buf, 10);
    TEST_ASSERT(ret < 0, "read(-1) should fail");
    TEST_ASSERT(errno == EBADF, "errno should be EBADF");
    return 0;
}

static int test_read_zero_len(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create");
    write(fd, "data", 4);

    char buf[4];
    int ret = read(fd, buf, 0);
    TEST_ASSERT_EQ(ret, 0, "read zero-length should return 0");

    close(fd);
    unlink(TFILE);
    return 0;
}

static int test_read_past_eof(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create");
    write(fd, "hi", 2);
    lseek(fd, 0, SEEK_SET);

    char buf[4];
    int ret = read(fd, buf, 2);
    TEST_ASSERT_EQ(ret, 2, "read 2 bytes");

    ret = read(fd, buf, 1);
    TEST_ASSERT_EQ(ret, 0, "read past EOF should return 0");

    close(fd);
    unlink(TFILE);
    return 0;
}

/* ---------- write 边界 ---------- */

static int test_write_bad_fd(void)
{
    cleanup();
    errno = 0;
    int ret = write(-1, "test", 4);
    TEST_ASSERT(ret < 0, "write(-1) should fail");
    TEST_ASSERT(errno == EBADF, "errno should be EBADF");
    return 0;
}

static int test_write_zero_len(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create");

    int ret = write(fd, "x", 0);
    TEST_ASSERT_EQ(ret, 0, "write zero-length should return 0");

    close(fd);
    unlink(TFILE);
    return 0;
}

/* ---------- lseek 边界 ---------- */

static int test_lseek_bad_fd(void)
{
    cleanup();
    errno = 0;
    off_t ret = lseek(-1, 0, SEEK_SET);
    TEST_ASSERT(ret < 0, "lseek(-1) should fail");
    TEST_ASSERT(errno == EBADF, "errno should be EBADF");
    return 0;
}

static int test_lseek_bad_whence(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create");

    errno = 0;
    off_t ret = lseek(fd, 0, 999);
    TEST_ASSERT(ret < 0, "lseek with bad whence should fail");
    TEST_ASSERT(errno == EINVAL, "errno should be EINVAL");

    close(fd);
    unlink(TFILE);
    return 0;
}

/* ---------- fstat 边界 ---------- */

static int test_fstat_bad_fd(void)
{
    cleanup();
    struct stat st;
    errno = 0;
    int ret = fstat(-1, &st);
    TEST_ASSERT(ret < 0, "fstat(-1) should fail");
    TEST_ASSERT(errno == EBADF, "errno should be EBADF");
    return 0;
}

static int test_stat_null_buf(void)
{
    cleanup();
    errno = 0;
    int ret = stat("/", NULL);
    TEST_ASSERT(ret < 0, "stat with NULL buf should fail");
    TEST_ASSERT(errno == EFAULT || errno == EINVAL,
                "errno should be EFAULT or EINVAL");
    return 0;
}

static int test_fstat_null_buf(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create");

    fstat(fd, NULL);
    /* 不检查具体 errno，只确保不会 crash */
    close(fd);
    unlink(TFILE);
    return 0;
}

/* ---------- ioctl 边界 ---------- */

static int test_ioctl_bad_fd(void)
{
    cleanup();
    errno = 0;
    int ret = ioctl(-1, 0, NULL);
    TEST_ASSERT(ret < 0, "ioctl(-1) should fail");
    TEST_ASSERT(errno == EBADF, "errno should be EBADF");
    return 0;
}

/* ---------- mkdir 边界 ---------- */

static int test_mkdir_null(void)
{
    cleanup();
    errno = 0;
    int ret = mkdir(NULL);
    TEST_ASSERT(ret < 0, "mkdir(NULL) should fail");
    TEST_ASSERT(errno == EFAULT || errno == EINVAL,
                "errno should be EFAULT or EINVAL");
    return 0;
}

/* ---------- unlink 边界 ---------- */

static int test_unlink_null(void)
{
    cleanup();
    errno = 0;
    int ret = unlink(NULL);
    TEST_ASSERT(ret < 0, "unlink(NULL) should fail");
    TEST_ASSERT(errno == EFAULT || errno == EINVAL,
                "errno should be EFAULT or EINVAL");
    return 0;
}

/* ---------- rename 边界 ---------- */

static int test_rename_null_src(void)
{
    cleanup();
    errno = 0;
    int ret = rename(NULL, "/x");
    TEST_ASSERT(ret < 0, "rename(NULL, ...) should fail");
    TEST_ASSERT(errno == EFAULT || errno == EINVAL,
                "errno should be EFAULT or EINVAL");
    return 0;
}

static int test_rename_nonexistent_src(void)
{
    cleanup();
    errno = 0;
    int ret = rename("/_no_such_file_xyz", "/_dst");
    TEST_ASSERT(ret < 0, "rename nonexistent should fail");
    TEST_ASSERT(errno == ENOENT, "errno should be ENOENT");
    return 0;
}

/* ---------- FD 耗尽 ---------- */

static int test_fd_exhaustion(void)
{
    cleanup();

    int fds[16];
    int count = 0;

    /*
     * fd 0/1/2 已被 stdin/stdout/stderr 占用。
     * 剩余 13 个槽位 (3-15) 可用于新 fd。
     * 第 14 次 open 应返回 EMFILE。
     */
    for (int i = 0; i < 14; i++)
    {
        int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
        if (fd < 0)
        {
            /* 应该在耗尽时报错 */
            TEST_ASSERT_FMT(errno == EMFILE || errno == ENFILE,
                            "fd %d should be EMFILE/ENFILE, got errno=%d",
                            count, errno);
            TEST_ASSERT_FMT(count >= 13,
                            "should exhaust at >=13, got %d fds", count);
            goto done;
        }
        fds[count++] = fd;
    }

    /* 如果到了这里，所有 14 次 open 都成功了，再试一次 */
    {
        int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
        TEST_ASSERT(fd < 0, "fd exhaustion should fail");
        TEST_ASSERT(errno == EMFILE || errno == ENFILE,
                    "errno should be EMFILE or ENFILE");
    }

done:
    /* 关闭所有打开的 fd */
    for (int i = 0; i < count; i++)
    {
        close(fds[i]);
    }
    unlink(TFILE);
    return 0;
}

/* ---------- 无效 syscall 号 ---------- */

static int test_nonexistent_syscall(void)
{
    cleanup();
    errno = 0;

    /* 直接调用 __syscall，syscall 号 999 不在 syscall_table 中 */
    long ret = __syscall(999, 0, 0, 0);
    TEST_ASSERT(ret < 0, "nonexistent syscall should fail");

    /* __syscall 直接返回负值，errno 通过 unistd.h 封装设置 */
    /* 这里 ret < 0 即可，具体 errno 取决于封装 */
    return 0;
}

/* ---------- 超出范围的 fd ---------- */

static int test_fd_out_of_range(void)
{
    cleanup();

    /* fd = 100 (远超 VFS_FD_MAX=16) */
    errno = 0;
    int ret = close(100);
    TEST_ASSERT(ret < 0, "close(100) should fail");
    TEST_ASSERT(errno == EBADF, "errno should be EBADF");
    return 0;
}

/* ---------- 套件 ---------- */

static const test_case_t s_tests_boundary[] = {
    TEST_CASE(test_open_null_path),
    TEST_CASE(test_open_empty_path),
    TEST_CASE(test_close_bad_fd),
    TEST_CASE(test_double_close),
    TEST_CASE(test_read_bad_fd),
    TEST_CASE(test_read_zero_len),
    TEST_CASE(test_read_past_eof),
    TEST_CASE(test_write_bad_fd),
    TEST_CASE(test_write_zero_len),
    TEST_CASE(test_lseek_bad_fd),
    TEST_CASE(test_lseek_bad_whence),
    TEST_CASE(test_fstat_bad_fd),
    TEST_CASE(test_stat_null_buf),
    TEST_CASE(test_fstat_null_buf),
    TEST_CASE(test_ioctl_bad_fd),
    TEST_CASE(test_mkdir_null),
    TEST_CASE(test_unlink_null),
    TEST_CASE(test_rename_null_src),
    TEST_CASE(test_rename_nonexistent_src),
    TEST_CASE(test_fd_exhaustion),
    TEST_CASE(test_nonexistent_syscall),
    TEST_CASE(test_fd_out_of_range),
};

const test_suite_t g_suite_boundary = {
    .name  = "Syscall Boundary Tests",
    .tests = s_tests_boundary,
    .count = sizeof(s_tests_boundary) / sizeof(s_tests_boundary[0]),
};
