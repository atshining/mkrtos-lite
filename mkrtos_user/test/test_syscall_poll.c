/**
 * @file test_syscall_poll.c
 * @brief poll() 系统调用测试
 *
 * 验证 POSIX poll() 在 ramfs（普通文件始终就绪）和
 * /dev/uart0（字符设备，依赖 RX 数据）上的行为。
 */

#include "test_fw.h"
#include <poll.h>
#include <string.h>

/* 测试用文件路径 */
#define TFILE "/_poll_test.txt"

static void cleanup(void)
{
    test_cleanup_fds();
    unlink(TFILE);
}

/* ================================================================
 * ramfs poll — 普通文件始终就绪
 * ================================================================ */

/**
 * @brief ramfs 文件 poll(POLLIN|POLLOUT, timeout=0) → 立即返回
 */
static int test_poll_ramfs_immediate(void)
{
    cleanup();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open ramfs file");

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN | POLLOUT;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 1, "poll should return 1 ready fd");
    TEST_ASSERT_FMT(pfd.revents & POLLIN, "POLLIN should be set, revents=0x%x", pfd.revents);
    TEST_ASSERT_FMT(pfd.revents & POLLOUT, "POLLOUT should be set, revents=0x%x", pfd.revents);

    close(fd);
    return 0;
}

/**
 * @brief ramfs 文件 poll(POLLIN, timeout=100ms) → 立即返回（无需等待）
 */
static int test_poll_ramfs_timeout_immediate(void)
{
    cleanup();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open ramfs file");

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;

    /* 文件始终就绪，即使有超时也应立即返回 */
    int ret = poll(&pfd, 1, 100);
    TEST_ASSERT_EQ(ret, 1, "poll should return 1 immediately even with timeout");
    TEST_ASSERT_FMT(pfd.revents & POLLIN, "POLLIN should be set, revents=0x%x", pfd.revents);

    close(fd);
    return 0;
}

/**
 * @brief ramfs 文件多次 poll 应保持就绪
 */
static int test_poll_ramfs_twice(void)
{
    cleanup();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open ramfs file");

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN | POLLOUT;

    /* 第一次 */
    pfd.revents = 0;
    int ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 1, "first poll should return 1");
    TEST_ASSERT(pfd.revents & POLLIN, "first poll POLLIN");

    /* 第二次 — 文件应持续就绪 */
    pfd.revents = 0;
    ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 1, "second poll should also return 1");
    TEST_ASSERT(pfd.revents & POLLIN, "second poll POLLIN");

    close(fd);
    return 0;
}

/* ================================================================
 * 无效 fd 处理
 * ================================================================ */

/**
 * @brief fd = -1 → 应跳过，不设置 revents
 */
static int test_poll_neg_fd(void)
{
    cleanup();

    struct pollfd pfd;
    pfd.fd = -1;
    pfd.events = POLLIN;
    pfd.revents = 0xffff;  /* 确保被正确清零 */

    /* fd=-1 应被跳过，返回 0（无就绪 fd） */
    int ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 0, "poll with fd=-1 should return 0");
    TEST_ASSERT_FMT(pfd.revents == 0, "revents should be 0 for fd=-1, got 0x%x", pfd.revents);

    return 0;
}

/**
 * @brief fd 未打开 → POLLNVAL
 */
static int test_poll_bad_fd(void)
{
    cleanup();

    struct pollfd pfd;
    pfd.fd = 15;  /* 未打开的高 fd */
    pfd.events = POLLIN;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 0);
    /* POLLNVAL 算作就绪 fd，返回值应为 1 */
    TEST_ASSERT_EQ(ret, 1, "poll with bad fd should return 1");
    TEST_ASSERT_FMT(pfd.revents & POLLNVAL, "POLLNVAL should be set, revents=0x%x", pfd.revents);

    return 0;
}

/**
 * @brief 混合有效和无效 fd
 */
static int test_poll_mixed_fds(void)
{
    cleanup();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open ramfs file");

    struct pollfd pfds[3];
    pfds[0].fd = -1;       /* 跳过 */
    pfds[0].events = POLLIN;
    pfds[0].revents = 0;

    pfds[1].fd = fd;       /* 有效，始终就绪 */
    pfds[1].events = POLLIN;
    pfds[1].revents = 0;

    pfds[2].fd = 99;       /* 无效 */
    pfds[2].events = POLLIN;
    pfds[2].revents = 0;

    int ret = poll(pfds, 3, 0);
    TEST_ASSERT_EQ(ret, 2, "should have 2 ready: fd and bad-fd");
    TEST_ASSERT_EQ(pfds[0].revents, 0, "fd=-1 revents should be 0");
    TEST_ASSERT(pfds[1].revents & POLLIN, "valid fd should be POLLIN");
    TEST_ASSERT(pfds[2].revents & POLLNVAL, "bad fd should be POLLNVAL");

    close(fd);
    return 0;
}

/* ================================================================
 * /dev/uart0 poll — 字符设备
 * ================================================================ */

/**
 * @brief uart0 非阻塞 poll (timeout=0) → 应立即返回
 *
 * 无数据时: POLLOUT 就绪（TX 始终可用），POLLIN 取决于 RX 缓冲区
 */
static int test_poll_uart0_nonblock(void)
{
    test_cleanup_fds();

    int fd = open("/dev/uart0", O_RDWR);
    TEST_ASSERT_OK(fd, "open /dev/uart0");

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN | POLLOUT;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 0);
    TEST_ASSERT(ret >= 0, "poll uart0 non-block should succeed");

    /*
     * POLLOUT 始终就绪（TX 总是可写），因此返回值至少为 1。
     * POLLIN 取决于是否有未读数据，不强制断言。
     */
    TEST_ASSERT_FMT(pfd.revents & POLLOUT,
                    "POLLOUT should be set on uart0, revents=0x%x", pfd.revents);
    TEST_ASSERT_FMT(!(pfd.revents & POLLNVAL),
                    "POLLNVAL should not be set on valid fd, revents=0x%x", pfd.revents);
    TEST_ASSERT_FMT(!(pfd.revents & POLLERR),
                    "POLLERR should not be set, revents=0x%x", pfd.revents);

    close(fd);
    return 0;
}

/**
 * @brief uart0 poll 带超时（无数据应超时返回 0）
 *
 * 正常运行时 UART 没有外部输入数据，poll(POLLIN, timeout=100ms)
 * 应超时返回 0。仅在请求 POLLIN 且不请求 POLLOUT 时测试超时行为。
 */
static int test_poll_uart0_timeout_no_data(void)
{
    test_cleanup_fds();

    int fd = open("/dev/uart0", O_RDWR);
    TEST_ASSERT_OK(fd, "open /dev/uart0");

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;  /* 仅请求读，无数据时应超时 */
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 100);
    /*
     * 若 UART RX 缓冲区在启动残留中恰好有数据，POLLIN 会就绪；
     * 正常情况应超时返回 0。
     */
    TEST_ASSERT(ret >= 0, "poll uart0 timeout should succeed");
    if (ret == 0)
    {
        TEST_ASSERT_EQ(pfd.revents, 0, "revents should be 0 on timeout");
    }
    else
    {
        /* 有残留数据，POLLIN 应被设置 */
        TEST_ASSERT(pfd.revents & POLLIN, "if not timeout, POLLIN should be set");
    }
    TEST_ASSERT_FMT(!(pfd.revents & POLLNVAL), "POLLNVAL should not be set");

    close(fd);
    return 0;
}

/**
 * @brief uart0 POLLOUT 始终就绪
 */
static int test_poll_uart0_pollout(void)
{
    test_cleanup_fds();

    int fd = open("/dev/uart0", O_RDWR);
    TEST_ASSERT_OK(fd, "open /dev/uart0");

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLOUT;
    pfd.revents = 0;

    /* POLLOUT 始终就绪，即使 timeout=0 也应立即返回 1 */
    int ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 1, "POLLOUT should always be ready on uart0");
    TEST_ASSERT_FMT(pfd.revents & POLLOUT,
                    "POLLOUT should be set, revents=0x%x", pfd.revents);

    close(fd);
    return 0;
}

/* ================================================================
 * 多 fd poll
 * ================================================================ */

/**
 * @brief 同时 poll ramfs 文件和 uart0
 *
 * ramfs 文件始终就绪，因此即使 uart0 无数据，poll 也应
 * 立即返回（至少 ramfs fd 就绪）。
 */
static int test_poll_multi_fds(void)
{
    cleanup();

    int fd_ram = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd_ram, "open ramfs file");

    int fd_uart = open("/dev/uart0", O_RDWR);
    TEST_ASSERT_OK(fd_uart, "open /dev/uart0");

    struct pollfd pfds[2];
    pfds[0].fd = fd_ram;
    pfds[0].events = POLLIN;
    pfds[0].revents = 0;

    pfds[1].fd = fd_uart;
    pfds[1].events = POLLOUT;
    pfds[1].revents = 0;

    /* ramfs 始终就绪 + uart0 POLLOUT 始终就绪 → 应立即返回 */
    int ret = poll(pfds, 2, 0);
    TEST_ASSERT_FMT(ret >= 1, "at least 1 fd should be ready, got %d", ret);
    TEST_ASSERT(pfds[0].revents & POLLIN, "ramfs POLLIN should be set");
    TEST_ASSERT(pfds[1].revents & POLLOUT, "uart0 POLLOUT should be set");

    close(fd_ram);
    close(fd_uart);
    return 0;
}

/* ================================================================
 * nfds 参数验证
 * ================================================================ */

/**
 * @brief nfds=0 → -EINVAL
 */
static int test_poll_zero_nfds(void)
{
    cleanup();

    errno = 0;
    struct pollfd pfd;
    int ret = poll(&pfd, 0, 0);
    TEST_ASSERT_EQ(ret, -1, "poll with nfds=0 should return -1");
    TEST_ASSERT_EQ(errno, EINVAL, "errno should be EINVAL");

    return 0;
}

/**
 * @brief fds=NULL → -EINVAL
 */
static int test_poll_null_fds(void)
{
    cleanup();

    errno = 0;
    int ret = poll(NULL, 1, 0);
    TEST_ASSERT_EQ(ret, -1, "poll with NULL fds should return -1");
    TEST_ASSERT_EQ(errno, EINVAL, "errno should be EINVAL");

    return 0;
}

/* ================================================================
 * 标准 fd (0/1/2) poll
 * ================================================================ */

/**
 * @brief stdout (fd 1) 应始终可写
 */
static int test_poll_stdout(void)
{
    test_cleanup_fds(); /* 不关 fd 0/1/2 */

    struct pollfd pfd;
    pfd.fd = 1; /* stdout → /dev/uart0 */
    pfd.events = POLLOUT;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 1, "stdout should be ready for write");
    TEST_ASSERT(pfd.revents & POLLOUT, "POLLOUT should be set on stdout");
    TEST_ASSERT_FMT(!(pfd.revents & POLLERR), "POLLERR should not be set");

    return 0;
}

/**
 * @brief stdin (fd 0) POLLOUT 始终就绪
 */
static int test_poll_stdin_pollout(void)
{
    test_cleanup_fds();

    struct pollfd pfd;
    pfd.fd = 0; /* stdin → /dev/uart0 */
    pfd.events = POLLOUT;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 1, "stdin should be ready for POLLOUT");
    TEST_ASSERT(pfd.revents & POLLOUT, "POLLOUT should be set on stdin");

    return 0;
}

/* ================================================================
 * fd 生命周期
 * ================================================================ */

/**
 * @brief close 后 poll → POLLNVAL
 */
static int test_poll_after_close(void)
{
    cleanup();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file");
    close(fd);

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 1, "closed fd should be reported");
    TEST_ASSERT_FMT(pfd.revents & POLLNVAL,
                    "POLLNVAL should be set on closed fd, revents=0x%x", pfd.revents);

    return 0;
}

/**
 * @brief 同一 fd 在 pollfd 数组中出现两次
 */
static int test_poll_same_fd_twice(void)
{
    cleanup();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file");

    struct pollfd pfds[2];
    pfds[0].fd = fd;
    pfds[0].events = POLLIN;
    pfds[0].revents = 0;

    pfds[1].fd = fd;
    pfds[1].events = POLLOUT;
    pfds[1].revents = 0;

    /* 同一 fd 出现两次，两次都应就绪 */
    int ret = poll(pfds, 2, 0);
    TEST_ASSERT_FMT(ret == 2, "same fd twice: both should be ready, got %d", ret);
    TEST_ASSERT(pfds[0].revents & POLLIN, "first should have POLLIN");
    TEST_ASSERT(pfds[1].revents & POLLOUT, "second should have POLLOUT");

    close(fd);
    return 0;
}

/* ================================================================
 * 更多事件组合
 * ================================================================ */

/**
 * @brief ramfs 仅请求 POLLOUT
 */
static int test_poll_ramfs_only_pollout(void)
{
    cleanup();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file");

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLOUT;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 1, "ramfs should be ready for POLLOUT");
    TEST_ASSERT(pfd.revents & POLLOUT, "POLLOUT should be set");
    TEST_ASSERT_FMT(!(pfd.revents & POLLIN),
                    "POLLIN should not be set when not requested, revents=0x%x",
                    pfd.revents);

    close(fd);
    return 0;
}

/**
 * @brief uart0 重复 poll 两次验证持续就绪
 */
static int test_poll_uart0_twice(void)
{
    test_cleanup_fds();

    int fd = open("/dev/uart0", O_RDWR);
    TEST_ASSERT_OK(fd, "open /dev/uart0");

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLOUT;

    /* 第一次 */
    pfd.revents = 0;
    int ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 1, "first poll: POLLOUT should be ready");
    TEST_ASSERT(pfd.revents & POLLOUT, "first poll: POLLOUT set");

    /* 第二次 — 持续就绪 */
    pfd.revents = 0;
    ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 1, "second poll: POLLOUT should still be ready");
    TEST_ASSERT(pfd.revents & POLLOUT, "second poll: POLLOUT set");

    close(fd);
    return 0;
}

/**
 * @brief uart0 较长超时（500ms，无数据应超时）
 */
static int test_poll_uart0_long_timeout(void)
{
    test_cleanup_fds();

    int fd = open("/dev/uart0", O_RDWR);
    TEST_ASSERT_OK(fd, "open /dev/uart0");

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 500);
    TEST_ASSERT(ret >= 0, "poll uart0 500ms should succeed");
    if (ret == 0)
    {
        TEST_ASSERT_EQ(pfd.revents, 0, "revents should be 0 on timeout");
    }
    else
    {
        TEST_ASSERT(pfd.revents & POLLIN, "if not timeout, POLLIN should be set");
    }
    TEST_ASSERT_FMT(!(pfd.revents & POLLNVAL), "POLLNVAL should not be set");

    close(fd);
    return 0;
}

/* ================================================================
 * 套件
 * ================================================================ */

static const test_case_t s_tests_poll[] = {
    /* ramfs — 普通文件始终就绪 */
    TEST_CASE(test_poll_ramfs_immediate),
    TEST_CASE(test_poll_ramfs_timeout_immediate),
    TEST_CASE(test_poll_ramfs_twice),
    TEST_CASE(test_poll_ramfs_only_pollout),

    /* 无效 fd */
    TEST_CASE(test_poll_neg_fd),
    TEST_CASE(test_poll_bad_fd),
    TEST_CASE(test_poll_mixed_fds),
    TEST_CASE(test_poll_after_close),

    /* /dev/uart0 — 字符设备 */
    TEST_CASE(test_poll_uart0_nonblock),
    TEST_CASE(test_poll_uart0_timeout_no_data),
    TEST_CASE(test_poll_uart0_long_timeout),
    TEST_CASE(test_poll_uart0_pollout),
    TEST_CASE(test_poll_uart0_twice),

    /* 标准 fd */
    TEST_CASE(test_poll_stdout),
    TEST_CASE(test_poll_stdin_pollout),

    /* 多 fd */
    TEST_CASE(test_poll_multi_fds),
    TEST_CASE(test_poll_same_fd_twice),

    /* 参数验证 */
    TEST_CASE(test_poll_zero_nfds),
    TEST_CASE(test_poll_null_fds),
};

const test_suite_t g_suite_poll = {
    .name  = "Poll Syscalls",
    .tests = s_tests_poll,
    .count = sizeof(s_tests_poll) / sizeof(s_tests_poll[0]),
};
