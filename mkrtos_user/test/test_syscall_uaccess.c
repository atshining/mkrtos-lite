/**
 * @file test_syscall_uaccess.c
 * @brief uaccess (mk_access_ok / mk_access_str_ok) 系统调用层数据合法性校验测试
 *
 * 验证内核在下列情况下正确返回 -EFAULT:
 *  - NULL 指针
 *  - 越界指针（远超出用户 RAM）
 *  - FLASH 地址用于写操作 (read(fd, flash_ptr, len))
 *  - ioctl 传入非法 arg 指针
 *  - 消息队列收发非法 buf/data 指针
 *  - 线程创建非法栈指针
 *
 * 同时验证合法访问不受影响（回归测试）。
 */

#include "test_fw.h"
#include <poll.h>
#include <string.h>
#include <thread.h>
#include <sync.h>

/* 测试用文件路径 */
#define TFILE "/_uaccess_test.txt"

/* ================================================================
 * 辅助函数
 * ================================================================ */

static void cleanup(void)
{
    test_cleanup_fds();
    unlink(TFILE);
}

/**
 * @brief 获取一个 FLASH (代码段) 地址用于 FLASH 读/写测试
 *
 * 返回当前函数的地址，在 MKRTOS 中用户态代码位于 FLASH。
 */
static inline const void *flash_addr(void)
{
    return (const void *)flash_addr;
}

/* ================================================================
 * 1. NULL 指针测试
 * ================================================================ */

/** NULL 路径传给 open → -EFAULT */
static int test_null_open(void)
{
    cleanup();
    TEST_ASSERT_ERRNO(open(NULL, O_RDONLY), EFAULT, "open(NULL)");
    return 0;
}

/** NULL buf 传给 read → -EFAULT */
static int test_null_read(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for null read test");

    TEST_ASSERT_ERRNO(read(fd, NULL, 10), EFAULT, "read(fd, NULL, 10)");
    close(fd);
    return 0;
}

/** NULL buf 传给 write → -EFAULT */
static int test_null_write(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for null write test");

    TEST_ASSERT_ERRNO(write(fd, NULL, 10), EFAULT, "write(fd, NULL, 10)");
    close(fd);
    return 0;
}

/** NULL path 传给 stat → -EFAULT */
static int test_null_stat(void)
{
    TEST_ASSERT_ERRNO(stat(NULL, NULL), EFAULT, "stat(NULL, NULL)");
    return 0;
}

/** NULL buf 传给 fstat → -EFAULT */
static int test_null_fstat(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for null fstat test");

    TEST_ASSERT_ERRNO(fstat(fd, NULL), EFAULT, "fstat(fd, NULL)");
    close(fd);
    return 0;
}

/** NULL fds 传给 poll → -EFAULT */
static int test_null_poll(void)
{
    TEST_ASSERT_ERRNO(poll(NULL, 1, 0), EFAULT, "poll(NULL, 1, 0)");
    return 0;
}

/** NULL path 传给 mkdir → -EFAULT */
static int test_null_mkdir(void)
{
    TEST_ASSERT_ERRNO(mkdir(NULL), EFAULT, "mkdir(NULL)");
    return 0;
}

/** NULL path 传给 unlink → -EFAULT */
static int test_null_unlink(void)
{
    TEST_ASSERT_ERRNO(unlink(NULL), EFAULT, "unlink(NULL)");
    return 0;
}

/** NULL path 传给 rename (两个都 NULL) → -EFAULT */
static int test_null_rename(void)
{
    TEST_ASSERT_ERRNO(rename(NULL, NULL), EFAULT, "rename(NULL, NULL)");
    return 0;
}

/* ================================================================
 * 2. 越界指针测试 (远超用户 RAM 范围)
 * ================================================================ */

#define BAD_PTR ((void *)0xFFFFFFFFUL)
#define BAD_PTR2 ((void *)0xDEADBEEFUL)

/** 越界路径传给 open → -EFAULT */
static int test_oob_open(void)
{
    TEST_ASSERT_ERRNO(open(BAD_PTR, O_RDONLY), EFAULT, "open(bad_ptr)");
    return 0;
}

/** 越界 buf 传给 read → -EFAULT */
static int test_oob_read(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for oob read test");

    TEST_ASSERT_ERRNO(read(fd, BAD_PTR, 10), EFAULT, "read(fd, bad_ptr, 10)");
    close(fd);
    return 0;
}

/** 越界 buf 传给 write → -EFAULT */
static int test_oob_write(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for oob write test");

    TEST_ASSERT_ERRNO(write(fd, BAD_PTR, 10), EFAULT, "write(fd, bad_ptr, 10)");
    close(fd);
    return 0;
}

/** 越界 buf 传给 fstat → -EFAULT */
static int test_oob_fstat(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for oob fstat test");

    TEST_ASSERT_ERRNO(fstat(fd, BAD_PTR), EFAULT, "fstat(fd, bad_ptr)");
    close(fd);
    return 0;
}

/** 越界 path 加越界 buf 传给 stat → -EFAULT */
static int test_oob_stat(void)
{
    struct stat st;
    /* 先测越界 buf */
    TEST_ASSERT_ERRNO(stat(TFILE, BAD_PTR), EFAULT, "stat(file, bad_ptr)");
    /* 再测越界 path */
    TEST_ASSERT_ERRNO(stat(BAD_PTR, &st), EFAULT, "stat(bad_ptr, &st)");
    return 0;
}

/** 越界 fds 传给 poll → -EFAULT */
static int test_oob_poll(void)
{
    TEST_ASSERT_ERRNO(poll(BAD_PTR, 1, 0), EFAULT, "poll(bad_ptr, 1, 0)");
    return 0;
}

/** 越界 path 传给 mkdir → -EFAULT */
static int test_oob_mkdir(void)
{
    TEST_ASSERT_ERRNO(mkdir(BAD_PTR), EFAULT, "mkdir(bad_ptr)");
    return 0;
}

/** 越界 path 传给 rmdir → -EFAULT */
static int test_oob_rmdir(void)
{
    TEST_ASSERT_ERRNO(rmdir(BAD_PTR), EFAULT, "rmdir(bad_ptr)");
    return 0;
}

/** 越界 path 传给 unlink → -EFAULT */
static int test_oob_unlink(void)
{
    TEST_ASSERT_ERRNO(unlink(BAD_PTR), EFAULT, "unlink(bad_ptr)");
    return 0;
}

/** 越界 oldpath/newpath 传给 rename → -EFAULT */
static int test_oob_rename(void)
{
    TEST_ASSERT_ERRNO(rename(BAD_PTR, BAD_PTR2), EFAULT, "rename(bad, bad)");
    return 0;
}

/** 越界 fds + 超大 nfds 传给 poll（触发溢出保护）→ -EINVAL */
static int test_poll_overflow_nfds(void)
{
    /* nfds 极大值会触发溢出检查 → -EINVAL */
    TEST_ASSERT_ERRNO(poll((void *)0x20000000, 0x40000000U, 0), EINVAL,
                      "poll(..., huge_nfds) overflow");
    return 0;
}

/* ================================================================
 * 3. FLASH 地址测试
 * ================================================================ */

/**
 * @brief read() 写回用户 buffer → VERIFY_WRITE 仅允许 RAM。
 *        传入 FLASH 地址应返回 -EFAULT。
 */
static int test_flash_read(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for flash read test");

    /* 先写入数据使文件非空 */
    TEST_ASSERT_EQ(write(fd, "hello", 5), 5, "write to file");

    /* seek 到开头再读 */
    TEST_ASSERT_EQ(lseek(fd, 0, SEEK_SET), 0, "seek to 0");

    /*
     * read() 需要 VERIFY_WRITE：内核将数据写入用户 buffer。
     * FLASH 地址不可写，应返回 -EFAULT。
     */
    TEST_ASSERT_ERRNO(read(fd, (void *)flash_addr(), 5), EFAULT,
                      "read to flash addr");
    close(fd);
    return 0;
}

/**
 * @brief write() 从 FLASH 读取数据 → VERIFY_READ 允许 FLASH。
 *        传入 FLASH 地址应该成功（读取代码段发送到文件）。
 */
static int test_flash_write(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for flash write test");

    /*
     * write() 使用 VERIFY_READ：内核从用户 buffer 读取数据。
     * FLASH (代码段) 对 task 可读，应该通过 access_ok。
     */
    int ret = write(fd, flash_addr(), 16);
    TEST_ASSERT_FMT(ret >= 0, "write from flash addr: ret=%d errno=%d", ret, errno);

    close(fd);
    return 0;
}

/**
 * @brief open() 传入无 \\0 终止的路径字符串 → -EFAULT
 *
 * 构造一段不含 \\0 的内存作为路径传给 open()，
 * mk_access_str_ok 在 maxlen 内找不到 \\0 应返回 -EFAULT。
 */
static int test_open_unterminated_path(void)
{
    char buf[64];
    /* 填满非零字节，确保 64 字节内无 \\0 */
    memset(buf, 'A', sizeof(buf));
    TEST_ASSERT_ERRNO(open(buf, O_RDONLY), EFAULT,
                      "open(unterminated) should EFAULT");
    return 0;
}

/* ================================================================
 * 4. 零长度访问测试 (size=0 应始终合法)
 * ================================================================ */

/** read(fd, buf, 0) → len=0：mk_access_ok 通过，VFS 层返回 0 */
static int test_zero_read(void)
{
    cleanup();
    char buf[1];
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for zero read test");

    /* len=0 时 mk_access_ok 永远返回 0，VFS 也应返回 0 */
    int ret = read(fd, buf, 0);
    TEST_ASSERT_FMT(ret == 0, "read(fd, buf, 0): expected 0, got %d errno=%d",
                    ret, errno);

    close(fd);
    return 0;
}

/** write(fd, buf, 0) → len=0：mk_access_ok 通过，VFS 层返回 0 */
static int test_zero_write(void)
{
    cleanup();
    char buf[1] = {0};
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for zero write test");

    int ret = write(fd, buf, 0);
    TEST_ASSERT_FMT(ret == 0, "write(fd, buf, 0): expected 0, got %d errno=%d",
                    ret, errno);

    close(fd);
    return 0;
}

/** poll(&pfd, 0, 0) → nfds=0 跳过 mk_access_ok，VFS 返回 0 */
static int test_zero_poll(void)
{
    struct pollfd pfd;
    pfd.fd = -1;
    pfd.events = 0;
    int ret = poll(&pfd, 0, 0);
    TEST_ASSERT_FMT(ret == 0 || (ret == -1 && errno == EINVAL), "poll(&pfd, 0, 0): expected 0, got %d errno=%d",
                    ret, errno);
    return 0;
}

/* ================================================================
 * 5. ioctl 非法指针测试 (驱动层 access_ok）
 * ================================================================ */

/* ---- UART ioctl 命令值 (来自内核 uart.h) ---- */
#define UIO_SET_BAUDRATE 0x01
#define UIO_GET_BAUDRATE 0x02
#define UIO_SET_CONFIG   0x03
#define UIO_GET_CONFIG   0x04
#define UIO_GET_BUF_INFO 0x10
#define UIO_SET_TX_MODE  0x20
#define UIO_GET_TX_MODE  0x21

/** UART GET_CONFIG 传入越界指针 → -EFAULT */
static int test_uart_ioctl_bad_get_config(void)
{
    cleanup();
    int fd = open("/dev/uart0", O_RDWR);
    if (fd < 0) { printf("  [SKIP] /dev/uart0 not available\n"); return 0; }
    TEST_ASSERT_ERRNO(ioctl(fd, UIO_GET_CONFIG, BAD_PTR), EFAULT,
                      "uart ioctl get_config bad ptr");
    close(fd);
    return 0;
}

/** UART SET_CONFIG 传入越界指针 → -EFAULT */
static int test_uart_ioctl_bad_set_config(void)
{
    cleanup();
    int fd = open("/dev/uart0", O_RDWR);
    if (fd < 0) { printf("  [SKIP] /dev/uart0 not available\n"); return 0; }
    TEST_ASSERT_ERRNO(ioctl(fd, UIO_SET_CONFIG, BAD_PTR), EFAULT,
                      "uart ioctl set_config bad ptr");
    close(fd);
    return 0;
}

/** UART GET_BAUDRATE 传入越界指针 → -EFAULT */
static int test_uart_ioctl_bad_get_baudrate(void)
{
    cleanup();
    int fd = open("/dev/uart0", O_RDWR);
    if (fd < 0) { printf("  [SKIP] /dev/uart0 not available\n"); return 0; }
    TEST_ASSERT_ERRNO(ioctl(fd, UIO_GET_BAUDRATE, BAD_PTR), EFAULT,
                      "uart ioctl get_baudrate bad ptr");
    close(fd);
    return 0;
}

/** UART SET_BAUDRATE 传入越界指针 → -EFAULT */
static int test_uart_ioctl_bad_set_baudrate(void)
{
    cleanup();
    int fd = open("/dev/uart0", O_RDWR);
    if (fd < 0) { printf("  [SKIP] /dev/uart0 not available\n"); return 0; }
    TEST_ASSERT_ERRNO(ioctl(fd, UIO_SET_BAUDRATE, BAD_PTR), EFAULT,
                      "uart ioctl set_baudrate bad ptr");
    close(fd);
    return 0;
}

/** UART GET_BUF_INFO 传入越界指针 → -EFAULT */
static int test_uart_ioctl_bad_buf_info(void)
{
    cleanup();
    int fd = open("/dev/uart0", O_RDWR);
    if (fd < 0) { printf("  [SKIP] /dev/uart0 not available\n"); return 0; }
    TEST_ASSERT_ERRNO(ioctl(fd, UIO_GET_BUF_INFO, BAD_PTR), EFAULT,
                      "uart ioctl get_buf_info bad ptr");
    close(fd);
    return 0;
}

/** UART SET_TX_MODE 传入越界指针 → -EFAULT */
static int test_uart_ioctl_bad_set_tx_mode(void)
{
    cleanup();
    int fd = open("/dev/uart0", O_RDWR);
    if (fd < 0) { printf("  [SKIP] /dev/uart0 not available\n"); return 0; }
    errno = 0;
    int r = ioctl(fd, UIO_SET_TX_MODE, BAD_PTR);
    int saved = errno;
    if (r == -1 && saved == ENOSYS) {
        printf("  [SKIP] TX_MODE not compiled\n");
        close(fd);
        return 0;
    }
    if (r != -1 || saved != EFAULT) {
        printf("  [FAIL] uart ioctl set_tx_mode bad ptr: expected errno=%d, got %d\n", EFAULT, saved);
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

/** UART GET_TX_MODE 传入越界指针 → -EFAULT */
static int test_uart_ioctl_bad_get_tx_mode(void)
{
    cleanup();
    int fd = open("/dev/uart0", O_RDWR);
    if (fd < 0) { printf("  [SKIP] /dev/uart0 not available\n"); return 0; }
    errno = 0;
    int r = ioctl(fd, UIO_GET_TX_MODE, BAD_PTR);
    int saved = errno;
    if (r == -1 && saved == ENOSYS) {
        printf("  [SKIP] TX_MODE not compiled\n");
        close(fd);
        return 0;
    }
    if (r != -1 || saved != EFAULT) {
        printf("  [FAIL] uart ioctl get_tx_mode bad ptr: expected errno=%d, got %d\n", EFAULT, saved);
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

/* ---- GPIO ioctl ---- */

#ifdef MK_GPIO_IOC_SET_PIN_CONFIG
/** GPIO SET_PIN_CONFIG 传入越界指针 → -EFAULT */
static int test_gpio_ioctl_bad_set_pin_config(void)
{
    cleanup();
    int fd = open("/dev/gpio0", O_RDWR);
    if (fd < 0)
    {
        printf("  [SKIP] /dev/gpio0 not available\n");
        return 0;
    }

    TEST_ASSERT_ERRNO(ioctl(fd, MK_GPIO_IOC_SET_PIN_CONFIG, BAD_PTR), EFAULT,
                      "gpio ioctl set_pin_config bad ptr");

    close(fd);
    return 0;
}
#endif

/* ================================================================
 * 6. 文件名边界测试
 * ================================================================ */

/** 正常路径应该成功（回归测试） */
static int test_valid_open(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open valid path");
    close(fd);
    return 0;
}

/** 正常 read/write 应该成功（回归测试） */
static int test_valid_read_write(void)
{
    cleanup();
    char buf[32];
    const char *msg = "hello uaccess";
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for valid rw test");

    int n = write(fd, msg, strlen(msg));
    TEST_ASSERT_EQ(n, (int)strlen(msg), "write to file");

    TEST_ASSERT_EQ(lseek(fd, 0, SEEK_SET), 0, "seek to 0");

    memset(buf, 0, sizeof(buf));
    n = read(fd, buf, sizeof(buf) - 1);
    TEST_ASSERT_EQ(n, (int)strlen(msg), "read from file");
    TEST_ASSERT(strcmp(buf, msg) == 0, "data matches");

    close(fd);
    return 0;
}

/** stat 正常路径和 buf 应该成功（回归测试） */
static int test_valid_stat(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for stat test");

    struct stat st;
    TEST_ASSERT_OK(stat(TFILE, &st), "stat valid path");
    TEST_ASSERT_OK(fstat(fd, &st), "fstat valid fd");

    close(fd);
    return 0;
}

/** 路径字符串在用户 RAM 边缘（栈上紧邻分配）应该成功 */
static int test_path_on_stack(void)
{
    cleanup();
    /* 栈上构造路径，确保在用户 RAM 内 */
    char path[64];
    memset(path, 0, sizeof(path));
    strcpy(path, TFILE);

    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open with stack path");
    close(fd);
    return 0;
}

/* ================================================================
 * 7. 消息队列非法指针测试
 * ================================================================ */

#define TEST_MQ_NAME "/_uaccess_mq_test"

/** mq_send/mq_recv 越界 data/buf → -EFAULT */
static int test_mq_bad_pointers(void)
{
    int h, ret;
    char normal_buf[16];

    /* 创建命名消息队列 */
    h = mq_create_named(TEST_MQ_NAME, 4, 16);
    if (h < 0)
    {
        printf("  [SKIP] mq_create_named failed (ret=%d errno=%d)\n", h, errno);
        return 0;
    }

    /* mq_send 越界 data → VERIFY_READ → -EFAULT */
    TEST_ASSERT_ERRNO(mq_send(h, BAD_PTR, 0), EFAULT,
                      "mq_send bad ptr should EFAULT");

    /* mq_recv 越界 buf → VERIFY_WRITE → -EFAULT */
    TEST_ASSERT_ERRNO(mq_recv(h, BAD_PTR, 0), EFAULT,
                      "mq_recv bad ptr should EFAULT");

    /* 正常收发应该成功（回归） */
    memset(normal_buf, 0xAB, sizeof(normal_buf));
    ret = mq_send(h, normal_buf, 0);
    TEST_ASSERT_FMT(ret == 0, "mq_send normal: expected 0, got %d errno=%d",
                    ret, errno);

    memset(normal_buf, 0, sizeof(normal_buf));
    ret = mq_recv(h, normal_buf, 0);
    TEST_ASSERT_FMT(ret == 16, "mq_recv normal: expected 16, got %d errno=%d",
                    ret, errno);

    sync_close(h);
    return 0;
}

/* ================================================================
 * 8. 线程创建非法栈指针测试
 * ================================================================ */

/** 线程创建传入越界栈指针 → 应失败 */
static int test_thread_create_bad_stack(void)
{
    /* sys_thread_create: mk_access_ok(VERIFY_WRITE, stack, stack_size) */
    int ret = thread_create(NULL, BAD_PTR, 4096, NULL);
    TEST_ASSERT_FMT(ret < 0, "thread_create with bad stack: expected <0, got %d", ret);

    return 0;
}

/** 线程创建传入 size=0 → 参数校验阶段就失败 */
static int test_thread_create_zero_stack(void)
{
    int ret = thread_create(NULL, BAD_PTR, 0, NULL);
    TEST_ASSERT_FMT(ret < 0, "thread_create with zero stack: expected <0, got %d", ret);

    return 0;
}

/* ================================================================
 * 9. poll 合法/越界组合测试
 * ================================================================ */

/** poll 正常使用应该成功（回归测试） */
static int test_valid_poll(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for poll test");

    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 0);
    TEST_ASSERT_EQ(ret, 1, "poll ramfs file");

    close(fd);
    return 0;
}

/* ================================================================
 * 10. rename 测试（双指针校验）
 * ================================================================ */

/** rename: oldpath 合法但 newpath 越界 → -EFAULT */
static int test_rename_bad_newpath(void)
{
    cleanup();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open file for rename test");
    close(fd);

    TEST_ASSERT_ERRNO(rename(TFILE, BAD_PTR), EFAULT,
                      "rename(good, bad) should EFAULT");
    return 0;
}

/** rename: newpath 合法但 oldpath 越界 → -EFAULT */
static int test_rename_bad_oldpath(void)
{
    TEST_ASSERT_ERRNO(rename(BAD_PTR, "/_new"), EFAULT,
                      "rename(bad, good) should EFAULT");
    return 0;
}

/* ================================================================
 * 测试用例注册
 * ================================================================ */

static const test_case_t s_tests_uaccess[] = {
    /* 1. NULL 指针 */
    TEST_CASE(test_null_open),
    TEST_CASE(test_null_read),
    TEST_CASE(test_null_write),
    TEST_CASE(test_null_stat),
    TEST_CASE(test_null_fstat),
    TEST_CASE(test_null_poll),
    TEST_CASE(test_null_mkdir),
    TEST_CASE(test_null_unlink),
    TEST_CASE(test_null_rename),

    /* 2. 越界指针 */
    TEST_CASE(test_oob_open),
    TEST_CASE(test_oob_read),
    TEST_CASE(test_oob_write),
    TEST_CASE(test_oob_fstat),
    TEST_CASE(test_oob_stat),
    TEST_CASE(test_oob_poll),
    TEST_CASE(test_oob_mkdir),
    TEST_CASE(test_oob_rmdir),
    TEST_CASE(test_oob_unlink),
    TEST_CASE(test_oob_rename),
    TEST_CASE(test_poll_overflow_nfds),

    /* 3. FLASH 地址测试 */
    TEST_CASE(test_flash_read),
    TEST_CASE(test_flash_write),
    TEST_CASE(test_open_unterminated_path),

    /* 4. 零长度访问 */
    TEST_CASE(test_zero_read),
    TEST_CASE(test_zero_write),
    TEST_CASE(test_zero_poll),

    /* 5. ioctl 非法指针 */
    TEST_CASE(test_uart_ioctl_bad_get_config),
    TEST_CASE(test_uart_ioctl_bad_set_config),
    TEST_CASE(test_uart_ioctl_bad_get_baudrate),
    TEST_CASE(test_uart_ioctl_bad_set_baudrate),
    TEST_CASE(test_uart_ioctl_bad_buf_info),
    TEST_CASE(test_uart_ioctl_bad_set_tx_mode),
    TEST_CASE(test_uart_ioctl_bad_get_tx_mode),

    /* 6. 正常访问回归测试 */
    TEST_CASE(test_valid_open),
    TEST_CASE(test_valid_read_write),
    TEST_CASE(test_valid_stat),
    TEST_CASE(test_path_on_stack),

    /* 7. 消息队列 */
    TEST_CASE(test_mq_bad_pointers),

    /* 8. 线程创建 */
    TEST_CASE(test_thread_create_bad_stack),
    TEST_CASE(test_thread_create_zero_stack),

    /* 9. poll 回归 */
    TEST_CASE(test_valid_poll),

    /* 10. rename 双指针 */
    TEST_CASE(test_rename_bad_newpath),
    TEST_CASE(test_rename_bad_oldpath),
};

const test_suite_t g_suite_uaccess = {
    .name  = "uaccess Syscalls",
    .tests = s_tests_uaccess,
    .count = sizeof(s_tests_uaccess) / sizeof(s_tests_uaccess[0]),
};
