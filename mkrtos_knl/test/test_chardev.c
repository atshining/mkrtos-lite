/**
 * @file test_chardev.c
 * @author ATShining (1358745329@qq.com)
 * @brief 字符设备框架测试
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <test.h>
#include <chardev.h>
#include <console.h>
#include <string.h>
#include <printk.h>

/* ================================================================
 * 测试辅助：Mock 设备
 * ================================================================ */

static uint8_t mock_rx_buf[64];
static uint8_t mock_tx_buf[64];
static int mock_tx_len;

static int mock_open(void *priv, int flags)
{
    (void)priv;
    (void)flags;
    return 0;
}

static int mock_close(void *priv)
{
    (void)priv;
    return 0;
}

static int mock_write(void *priv, const uint8_t *buf, size_t len, int flags)
{
    (void)priv;
    (void)flags;
    if (len > sizeof(mock_tx_buf))
    {
        len = sizeof(mock_tx_buf);
    }
    memcpy(mock_tx_buf, buf, len);
    mock_tx_len = (int)len;
    return (int)len;
}

static int mock_read(void *priv, uint8_t *buf, size_t len, int flags)
{
    (void)priv;
    (void)flags;
    if (len > sizeof(mock_rx_buf))
    {
        len = sizeof(mock_rx_buf);
    }
    memcpy(buf, mock_rx_buf, len);
    return (int)len;
}

static int mock_ioctl(void *priv, int cmd, void *arg)
{
    (void)priv;
    (void)cmd;
    (void)arg;
    return 0;
}

static const mk_chardev_ops_t mock_ops = {
    .open  = mock_open,
    .close = mock_close,
    .write = mock_write,
    .read  = mock_read,
    .ioctl = mock_ioctl,
};

static mk_chardev_t mock_dev = {
    .name = "mock0",
    .priv = NULL,
    .ops = &mock_ops,
};

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 测试设备注册与查找
 */
static int test_chardev_register_find(void)
{
    mk_chardev_t *found;

    /* 注册 mock 设备 */
    int ret = mk_chardev_register(&mock_dev);
    TEST_ASSERT(ret == 0, "mk_chardev_register should return 0");

    /* 按名称查找 */
    found = mk_chardev_find("mock0");
    TEST_ASSERT(found == &mock_dev, "mk_chardev_find should return the registered device");

    /* 查找不存在的设备 */
    found = mk_chardev_find("nonexistent");
    TEST_ASSERT(found == NULL, "mk_chardev_find should return NULL for unknown device");

    /* 重复注册同名设备应失败 */
    mk_chardev_t dup_dev = {
        .name = "mock0",
        .priv = NULL,
        .ops = &mock_ops,
    };
    ret = mk_chardev_register(&dup_dev);
    TEST_ASSERT(ret != 0, "mk_chardev_register duplicate name should fail");

    return 0;
}

/**
 * @brief 测试设备读写
 */
static int test_chardev_write_read(void)
{
    const char *test_str = "hello chardev";
    uint8_t rx_buf[64];
    int ret;

    /* 写入数据 */
    ret = mk_chardev_write(&mock_dev, (const uint8_t *)test_str, strlen(test_str), 0);
    TEST_ASSERT(ret == (int)strlen(test_str), "mk_chardev_write should write all bytes");

    /* 验证写入的数据 */
    TEST_ASSERT(mock_tx_len == (int)strlen(test_str),
                "mock write should receive correct length");
    TEST_ASSERT(memcmp(mock_tx_buf, test_str, strlen(test_str)) == 0,
                "mock write should receive correct data");

    /* 准备读取数据 */
    memcpy(mock_rx_buf, "response", 9);

    /* 读取数据 */
    memset(rx_buf, 0, sizeof(rx_buf));
    ret = mk_chardev_read(&mock_dev, rx_buf, 8, 0);
    TEST_ASSERT(ret == 8, "mk_chardev_read should read requested bytes");
    TEST_ASSERT(memcmp(rx_buf, "response", 8) == 0,
                "mk_chardev_read should return correct data");

    return 0;
}

/**
 * @brief 测试参数校验
 */
static int test_chardev_param_validation(void)
{
    mk_chardev_t null_ops_dev = {
        .name = "null_ops",
        .priv = NULL,
        .ops = NULL,
    };
    int ret;

    /* 注册NULL设备 */
    ret = mk_chardev_register(NULL);
    TEST_ASSERT(ret != 0, "mk_chardev_register(NULL) should fail");

    /* 注册无名称设备 */
    mk_chardev_t no_name_dev = {
        .name = NULL,
        .priv = NULL,
        .ops = &mock_ops,
    };
    ret = mk_chardev_register(&no_name_dev);
    TEST_ASSERT(ret != 0, "mk_chardev_register(no name) should fail");

    /* 向NULL设备写入 */
    ret = mk_chardev_write(NULL, (const uint8_t *)"test", 4, 0);
    TEST_ASSERT(ret < 0, "mk_chardev_write(NULL) should fail");

    /* 从NULL设备读取 */
    ret = mk_chardev_read(NULL, (uint8_t *)"test", 4, 0);
    TEST_ASSERT(ret < 0, "mk_chardev_read(NULL) should fail");

    /* 查找NULL名称 */
    mk_chardev_t *found = mk_chardev_find(NULL);
    TEST_ASSERT(found == NULL, "mk_chardev_find(NULL) should return NULL");

    return 0;
}

/**
 * @brief 测试控制台输出函数存在
 */
static int test_console_api_exists(void)
{
    /* 验证 mk_console_putc 可调用（不崩溃） */
    /* 由于 console 可能未初始化（无 uart0 设备），这里仅测试 API 链接正确 */

    /* 直接测试 mk_console_write 不会因空指针崩溃 */
    mk_console_write(NULL, 0); /* 应该安全返回 */

    TEST_ASSERT(1, "console API is callable");

    return 0;
}

static int test_chardev_teardown(void) {
    // 注销设备
    mk_chardev_unregister(&mock_dev);
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t chardev_tests[] = {
    {"chardev_register_find", test_chardev_register_find},
    {"chardev_write_read", test_chardev_write_read},
    {"chardev_param_validation", test_chardev_param_validation},
    {"console_api_exists", test_console_api_exists},
    {"chardev_teardown", test_chardev_teardown}
};

test_suite_t chardev_test_suite = {
    .name = "chardev",
    .tests = chardev_tests,
    .count = ARRARY_LEN(chardev_tests),
};
