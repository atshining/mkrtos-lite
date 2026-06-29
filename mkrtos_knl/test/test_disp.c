/**
 * @file test_disp.c
 * @author ATShining (1358745329@qq.com)
 * @brief 显示子系统内核测试
 * @version 0.1
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2024-2026
 *
 * 使用真实 SSD0323 设备 (/dev/fb0) 进行测试。
 * 依赖 SPI1 和 GPIOD 子系统已初始化。
 */
#include <test.h>
#include <chardev.h>
#include <disp_core.h>
#include <string.h>

/* 测试辅助：打开 fb0 设备 */
static mk_chardev_t *open_fb0(void)
{
    mk_chardev_t *cdev = mk_chardev_find("fb0");
    if (!cdev)
    {
        mk_printkln("  [SKIP] /dev/fb0 not found (SSD0323 not initialized?)");
        return NULL;
    }
    mk_chardev_open(cdev, 0);
    return cdev;
}

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 验证显示设备已注册
 */
static int test_disp_register(void)
{
    mk_chardev_t *cdev = mk_chardev_find("fb0");
    TEST_ASSERT(cdev != NULL, "mk_chardev_find(\"fb0\") should succeed");
    return 0;
}

/**
 * @brief 验证 MK_DISP_IOC_GET_INFO 返回正确参数
 */
static int test_disp_get_info(void)
{
    mk_chardev_t *cdev = open_fb0();
    if (!cdev) return 0; /* 跳过 */

    mk_disp_info_t info;
    int ret = mk_chardev_ioctl(cdev, MK_DISP_IOC_GET_INFO, &info);
    TEST_ASSERT(ret == 0, "MK_DISP_IOC_GET_INFO should succeed");
    TEST_ASSERT(info.width == 128, "width should be 128");
    TEST_ASSERT(info.height == 64, "height should be 64");
    TEST_ASSERT(info.bpp == 4, "bpp should be 4");
    TEST_ASSERT(info.fb_size == 4096, "fb_size should be 4096");

    mk_chardev_close(cdev);
    return 0;
}

/**
 * @brief 验证写入-读回一致性
 */
static int test_disp_write_read(void)
{
    mk_chardev_t *cdev = open_fb0();
    if (!cdev) return 0;

    /* 写入测试图案 (0x00, 0x11, 0x22, ... 0xFF 循环) */
    uint8_t pattern[256];
    for (int i = 0; i < 256; i++)
    {
        pattern[i] = (uint8_t)i;
    }

    /* 写入 4096 字节 (16 次 pattern 循环) */
    for (int i = 0; i < 16; i++)
    {
        int w = mk_chardev_write(cdev, pattern, 256, 0);
        TEST_ASSERT(w == 256, "write 256 bytes should succeed");
    }

    /* 重新定位到开头并读回 */
    uint32_t pos = 0;
    int ret = mk_chardev_ioctl(cdev, MK_DISP_IOC_SEEK, &pos);
    TEST_ASSERT(ret == 0, "MK_DISP_IOC_SEEK(0) should succeed");

    uint8_t rbuf[256];
    for (int i = 0; i < 16; i++)
    {
        int r = mk_chardev_read(cdev, rbuf, 256, 0);
        TEST_ASSERT(r == 256, "read 256 bytes should succeed");
        for (int j = 0; j < 256; j++)
        {
            if (rbuf[j] != pattern[j])
            {
                mk_printkln("  [FAIL] readback mismatch at byte %d: "
                         "expected 0x%02X, got 0x%02X",
                         i * 256 + j, pattern[j], rbuf[j]);
                mk_chardev_close(cdev);
                return -1;
            }
        }
    }

    mk_chardev_close(cdev);
    return 0;
}

/**
 * @brief 验证 MK_DISP_IOC_CLEAR 清屏操作
 */
static int test_disp_clear(void)
{
    mk_chardev_t *cdev = open_fb0();
    if (!cdev) return 0;

    /* 先写入非零数据 */
    uint8_t fill[256];
    memset(fill, 0xFF, sizeof(fill));
    for (int i = 0; i < 16; i++)
    {
        mk_chardev_write(cdev, fill, 256, 0);
    }

    /* 清屏 */
    int ret = mk_chardev_ioctl(cdev, MK_DISP_IOC_CLEAR, NULL);
    TEST_ASSERT(ret == 0, "MK_DISP_IOC_CLEAR should succeed");

    /* 读回验证全部为 0 */
    uint32_t pos = 0;
    mk_chardev_ioctl(cdev, MK_DISP_IOC_SEEK, &pos);

    uint8_t rbuf[256];
    for (int i = 0; i < 16; i++)
    {
        int r = mk_chardev_read(cdev, rbuf, 256, 0);
        TEST_ASSERT(r == 256, "read should succeed");
        for (int j = 0; j < 256; j++)
        {
            if (rbuf[j] != 0x00)
            {
                mk_printkln("  [FAIL] clear failed: byte %d = 0x%02X",
                         i * 256 + j, rbuf[j]);
                mk_chardev_close(cdev);
                return -1;
            }
        }
    }

    mk_chardev_close(cdev);
    return 0;
}

/**
 * @brief 验证 MK_DISP_IOC_FLUSH 不崩溃
 */
static int test_disp_flush(void)
{
    mk_chardev_t *cdev = open_fb0();
    if (!cdev) return 0;

    /* 写入数据后刷新 */
    uint8_t fill[256];
    memset(fill, 0x88, sizeof(fill));
    for (int i = 0; i < 16; i++)
    {
        mk_chardev_write(cdev, fill, 256, 0);
    }

    int ret = mk_chardev_ioctl(cdev, MK_DISP_IOC_FLUSH, NULL);
    TEST_ASSERT(ret == 0, "MK_DISP_IOC_FLUSH should succeed");

    /* 全屏刷新 */
    ret = mk_chardev_ioctl(cdev, MK_DISP_IOC_FLUSH_ALL, NULL);
    TEST_ASSERT(ret == 0, "MK_DISP_IOC_FLUSH_ALL should succeed");

    mk_chardev_close(cdev);
    return 0;
}

/**
 * @brief 验证无效参数处理
 */
static int test_disp_invalid(void)
{
    mk_chardev_t *cdev = open_fb0();
    if (!cdev) return 0;

    /* NULL arg for GET_INFO */
    int ret = mk_chardev_ioctl(cdev, MK_DISP_IOC_GET_INFO, NULL);
    TEST_ASSERT(ret == -EINVAL, "GET_INFO(NULL) should return -EINVAL");

    /* 无效 SEEK 位置 */
    uint32_t bad_pos = 4096;
    ret = mk_chardev_ioctl(cdev, MK_DISP_IOC_SEEK, &bad_pos);
    TEST_ASSERT(ret == -EINVAL, "SEEK(4096) should return -EINVAL");

    mk_chardev_close(cdev);
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t disp_test_cases[] = {
    { "disp_register",  test_disp_register },
    { "disp_get_info",  test_disp_get_info },
    { "disp_write_read",test_disp_write_read },
    { "disp_clear",     test_disp_clear },
    { "disp_flush",     test_disp_flush },
    { "disp_invalid",   test_disp_invalid },
};

test_suite_t disp_test_suite = {
    .name  = "Display Subsystem",
    .tests = disp_test_cases,
    .count = (int)ARRARY_LEN(disp_test_cases),
};
