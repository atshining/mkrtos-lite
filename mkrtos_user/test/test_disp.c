/**
 * @file test_disp.c
 * @brief 显示设备 (/dev/fb0) 用户态系统调用测试
 *
 * 通过 open/read/write/ioctl 系统调用验证显示子系统。
 * 需要 SSD0323 驱动已注册 (/dev/fb0)。
 */
#include "test_fw.h"
#include <disp.h>
#include <errno.h>

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 验证可以打开 /dev/fb0
 */
static int test_fb_open(void)
{
    test_cleanup_fds();

    int fd = open("/dev/fb0", O_RDWR);
    TEST_ASSERT(fd >= 0, "open /dev/fb0 O_RDWR");

    int ret = close(fd);
    TEST_ASSERT(ret == 0, "close /dev/fb0");

    return 0;
}

/**
 * @brief 验证 DISP_IOC_GET_INFO 返回正确参数
 */
static int test_fb_get_info(void)
{
    test_cleanup_fds();

    int fd = open("/dev/fb0", O_RDWR);
    TEST_ASSERT(fd >= 0, "open /dev/fb0");

    disp_info_t info;
    int ret = ioctl(fd, DISP_IOC_GET_INFO, &info);
    TEST_ASSERT(ret == 0, "DISP_IOC_GET_INFO");
    TEST_ASSERT(info.width == 128, "width == 128");
    TEST_ASSERT(info.height == 64, "height == 64");
    TEST_ASSERT(info.bpp == 4, "bpp == 4");
    TEST_ASSERT(info.fb_size == 4096, "fb_size == 4096");

    close(fd);
    return 0;
}

/**
 * @brief 写入棋盘格图案并验证读回
 *
 * 每字节写入 0xF0 (高 2 像素亮, 低 2 像素暗) 形成竖条纹。
 */
static int test_fb_write_pattern(void)
{
    test_cleanup_fds();

    int fd = open("/dev/fb0", O_RDWR);
    TEST_ASSERT(fd >= 0, "open /dev/fb0");

    /* 写入棋盘格图案: 交替的 0xF0 和 0x0F */
    uint8_t pattern[4096];
    for (int i = 0; i < 4096; i++)
    {
        pattern[i] = (i & 1) ? 0x0F : 0xF0;
    }
    ssize_t w = write(fd, pattern, 4096);
    TEST_ASSERT(w == 4096, "write 4096 bytes");

    /* 刷新到显示 */
    int ret = ioctl(fd, DISP_IOC_FLUSH_ALL, NULL);
    TEST_ASSERT(ret == 0, "DISP_IOC_FLUSH_ALL");

    /* 定位到开头读回 */
    uint32_t pos = 0;
    ret = ioctl(fd, DISP_IOC_SEEK, &pos);
    TEST_ASSERT(ret == 0, "DISP_IOC_SEEK(0)");

    uint8_t rbuf[1024];
    for (int i = 0; i < 4; i++)
    {
        ssize_t r = read(fd, rbuf, 1024);
        TEST_ASSERT(r == 1024, "read 1024 bytes");
        for (int j = 0; j < 1024; j++)
        {
            if (rbuf[j] != pattern[i * 1024 + j])
            {
                printf("  [FAIL] mismatch at byte %d: want 0x%02X got 0x%02X\n",
                       i * 1024 + j, pattern[i * 1024 + j], rbuf[j]);
                close(fd);
                return -1;
            }
        }
    }

    close(fd);
    return 0;
}

/**
 * @brief 验证 DISP_IOC_CLEAR 清屏
 */
static int test_fb_clear(void)
{
    test_cleanup_fds();

    int fd = open("/dev/fb0", O_RDWR);
    TEST_ASSERT(fd >= 0, "open /dev/fb0");

    /* 先写入非零数据 */
    uint8_t fill[512];
    memset(fill, 0xFF, sizeof(fill));
    for (int i = 0; i < 8; i++)
    {
        write(fd, fill, 512);
    }

    /* 清屏 */
    int ret = ioctl(fd, DISP_IOC_CLEAR, NULL);
    TEST_ASSERT(ret == 0, "DISP_IOC_CLEAR");

    /* 读回验证 */
    uint32_t pos = 0;
    ioctl(fd, DISP_IOC_SEEK, &pos);

    uint8_t rbuf[512];
    for (int i = 0; i < 8; i++)
    {
        ssize_t r = read(fd, rbuf, 512);
        TEST_ASSERT(r == 512, "read 512 bytes");
        for (int j = 0; j < 512; j++)
        {
            if (rbuf[j] != 0x00)
            {
                printf("  [FAIL] clear failed at byte %d: 0x%02X\n",
                       i * 512 + j, rbuf[j]);
                close(fd);
                return -1;
            }
        }
    }

    close(fd);
    return 0;
}

/**
 * @brief 验证错误处理
 */
static int test_fb_errors(void)
{
    test_cleanup_fds();

    /* 打开不存在的设备 */
    int fd = open("/dev/fb9", O_RDWR);
    TEST_ASSERT(fd < 0, "open /dev/fb9 should fail");

    /* 打开 fb0 验证 NULL 参数处理 */
    fd = open("/dev/fb0", O_RDWR);
    TEST_ASSERT(fd >= 0, "open /dev/fb0");

    int ret = ioctl(fd, DISP_IOC_GET_INFO, NULL);
    TEST_ASSERT(ret < 0, "GET_INFO(NULL) should fail");

    /* 无效的 ioctl 命令 */
    ret = ioctl(fd, 0xFF, NULL);
    TEST_ASSERT(ret < 0, "invalid ioctl should fail");

    close(fd);
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static const test_case_t disp_tests[] = {
    TEST_CASE(test_fb_open),
    TEST_CASE(test_fb_get_info),
    TEST_CASE(test_fb_write_pattern),
    TEST_CASE(test_fb_clear),
    TEST_CASE(test_fb_errors),
};

const test_suite_t g_suite_disp = {
    .name  = "Display (/dev/fb0)",
    .tests = disp_tests,
    .count = (int)(sizeof(disp_tests) / sizeof(disp_tests[0])),
};
