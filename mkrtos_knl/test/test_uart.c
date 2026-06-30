/**
 * @file test_uart.c
 * @author ATShining (1358745329@qq.com)
 * @brief UART 驱动测试套件 — 配置/ioctl/生命周期测试
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 测试 UART 字符设备接口的 ioctl、open/close 和 poll 功能。
 * 不依赖实际串口收发（RX/TX 需要外部硬件配合），仅测试配置路径。
 */
#include <test.h>
#include <chardev.h>
#include <uart.h>
#include <string.h>
#include <err.h>
#include <fcntl.h>
#include <poll.h>

/* ================================================================
 * 测试辅助
 * ================================================================ */

/** 测试中使用的 UART 设备名称（USART1，默认使能） */
#define TEST_UART_DEV  "uart0"

/**
 * @brief 打开测试 UART 设备（非阻塞模式）
 *
 * @param dev 输出：设备指针
 * @return 0 成功，负值失败
 */
static int uart_test_open(mk_chardev_t **dev)
{
    mk_chardev_t *d;

    d = mk_chardev_find(TEST_UART_DEV);
    if (!d)
    {
        mk_printkln("  [SKIP] %s not found — is CONFIG_DRV_UART_STM32_USART1 enabled?",
                    TEST_UART_DEV);
        return -ENODEV;
    }

    /* 使用非阻塞模式打开，避免 RX 路径阻塞测试 */
    mk_chardev_open(d, O_NONBLOCK);
    *dev = d;
    return 0;
}

/**
 * @brief 关闭测试 UART 设备
 */
static void uart_test_close(mk_chardev_t *dev)
{
    if (dev)
    {
        mk_chardev_close(dev);
        mk_chardev_put(dev);
    }
}

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 测试 UART 设备打开和关闭
 *
 * 验证 chardev 注册成功，open/close 不崩溃。
 */
static int test_uart_open_close(void)
{
    mk_chardev_t *dev;

    /* 查找设备 */
    dev = mk_chardev_find(TEST_UART_DEV);
    TEST_ASSERT(dev != NULL, "uart0 should be registered");

    /* 打开设备（非阻塞模式） */
    {
        int ret = mk_chardev_open(dev, O_NONBLOCK);
        TEST_ASSERT(ret == 0, "uart open should succeed");
    }

    /* 再次打开（验证多次打开不崩溃） */
    {
        /* chardev_open 本身是幂等的，再次调用应成功 */
        int ret = mk_chardev_open(dev, O_NONBLOCK);
        TEST_ASSERT(ret == 0, "uart open twice should succeed");
    }

    /* 关闭设备 */
    {
        int ret = mk_chardev_close(dev);
        TEST_ASSERT(ret == 0, "uart close should succeed");
    }

    /* 重新打开（验证 close 后 reopen 正常） */
    {
        int ret = mk_chardev_open(dev, O_RDWR);
        TEST_ASSERT(ret == 0, "uart reopen after close should succeed");
        mk_chardev_close(dev);
    }

    mk_chardev_put(dev);
    return 0;
}

/**
 * @brief 测试波特率设置和获取
 *
 * 验证 MK_UART_IOC_SET_BAUDRATE / GET_BAUDRATE ioctl 路径。
 */
static int test_uart_baudrate_config(void)
{
    mk_chardev_t *dev;
    uint32_t baud;
    int ret;

    ret = uart_test_open(&dev);
    if (ret < 0)
    {
        return 0; /* 设备不存在，跳过测试 */
    }

    /* 获取默认波特率 */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_BAUDRATE, &baud);
    TEST_ASSERT(ret == 0, "GET_BAUDRATE should succeed");
    TEST_ASSERT(baud == 115200, "default baudrate should be 115200");

    /* 设置新波特率 */
    baud = 9600;
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_SET_BAUDRATE, &baud);
    TEST_ASSERT(ret == 0, "SET_BAUDRATE to 9600 should succeed");

    /* 回读验证 */
    baud = 0;
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_BAUDRATE, &baud);
    TEST_ASSERT(ret == 0, "GET_BAUDRATE after set should succeed");
    TEST_ASSERT(baud == 9600, "baudrate should be 9600 after set");

    /* 恢复默认波特率 */
    baud = 115200;
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_SET_BAUDRATE, &baud);
    TEST_ASSERT(ret == 0, "SET_BAUDRATE restore should succeed");

    uart_test_close(dev);
    return 0;
}

/**
 * @brief 测试完整配置设置和获取
 *
 * 验证 MK_UART_IOC_SET_CONFIG / GET_CONFIG ioctl 路径。
 */
static int test_uart_full_config(void)
{
    mk_chardev_t *dev;
    mk_uart_config_t cfg;
    int ret;

    ret = uart_test_open(&dev);
    if (ret < 0)
    {
        return 0;
    }

    /* 获取默认配置 */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_CONFIG, &cfg);
    TEST_ASSERT(ret == 0, "GET_CONFIG should succeed");
    TEST_ASSERT(cfg.baudrate == 115200, "default baudrate in config should be 115200");

    /*
     * 设置新配置（使用当前配置修改波特率，保留其他字段）。
     * 注意：word_len/stop_bits/parity/flow_ctrl 使用 BSP 枚举值，
     * 这里从默认配置继承，仅修改波特率做最小变更测试。
     */
    {
        mk_uart_config_t new_cfg = cfg;
        new_cfg.baudrate = 38400;
        ret = mk_chardev_ioctl(dev, MK_UART_IOC_SET_CONFIG, &new_cfg);
        TEST_ASSERT(ret == 0, "SET_CONFIG should succeed");

        /* 回读验证 */
        memset(&cfg, 0, sizeof(cfg));
        ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_CONFIG, &cfg);
        TEST_ASSERT(ret == 0, "GET_CONFIG after set should succeed");
        TEST_ASSERT(cfg.baudrate == 38400, "baudrate should be 38400 after SET_CONFIG");
    }

    /* 恢复默认 */
    cfg.baudrate = 115200;
    mk_chardev_ioctl(dev, MK_UART_IOC_SET_BAUDRATE, &cfg.baudrate);

    uart_test_close(dev);
    return 0;
}

/**
 * @brief 测试缓冲区信息获取
 *
 * 验证 MK_UART_IOC_GET_BUF_INFO ioctl。
 */
static int test_uart_buffer_info(void)
{
    mk_chardev_t *dev;
    mk_uart_buf_info_t info;
    int ret;

    ret = uart_test_open(&dev);
    if (ret < 0)
    {
        return 0;
    }

    /* 获取缓冲区信息 */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_BUF_INFO, &info);
    TEST_ASSERT(ret == 0, "GET_BUF_INFO should succeed");
    TEST_ASSERT(info.rx_size > 0, "rx_size should be > 0");
    TEST_ASSERT(info.rx_count >= 0, "rx_count should be >= 0");
    TEST_ASSERT(info.rx_count <= info.rx_size,
                "rx_count should be <= rx_size");

    uart_test_close(dev);
    return 0;
}

/**
 * @brief 测试 RX 缓冲区清空
 *
 * 验证 MK_UART_IOC_FLUSH_RX ioctl。
 */
static int test_uart_flush_rx(void)
{
    mk_chardev_t *dev;
    int ret;

    ret = uart_test_open(&dev);
    if (ret < 0)
    {
        return 0;
    }

    /* 清空 RX 缓冲区（即使为空也应成功） */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_FLUSH_RX, NULL);
    TEST_ASSERT(ret == 0, "FLUSH_RX on empty buffer should succeed");

    /* 重复清空验证幂等性 */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_FLUSH_RX, NULL);
    TEST_ASSERT(ret == 0, "FLUSH_RX twice should succeed");

    uart_test_close(dev);
    return 0;
}

#if IS_ENABLED(CONFIG_UART_INTERRUPT_TX)
/**
 * @brief 测试 TX 模式切换（需 CONFIG_UART_INTERRUPT_TX）
 *
 * 验证 MK_UART_IOC_SET_TX_MODE / GET_TX_MODE ioctl。
 */
static int test_uart_tx_mode(void)
{
    mk_chardev_t *dev;
    int mode;
    int ret;

    ret = uart_test_open(&dev);
    if (ret < 0)
    {
        return 0;
    }

    /* 默认应为轮询模式 */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_TX_MODE, &mode);
    TEST_ASSERT(ret == 0, "GET_TX_MODE should succeed");
    TEST_ASSERT(mode == 0, "default TX mode should be poll (0)");

    /* 切换到中断模式 */
    mode = 1;
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_SET_TX_MODE, &mode);
    TEST_ASSERT(ret == 0, "SET_TX_MODE to irq should succeed");

    /* 回读验证 */
    mode = -1;
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_TX_MODE, &mode);
    TEST_ASSERT(ret == 0, "GET_TX_MODE after set should succeed");
    TEST_ASSERT(mode == 1, "TX mode should be irq (1) after set");

    /* 切回轮询模式 */
    mode = 0;
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_SET_TX_MODE, &mode);
    TEST_ASSERT(ret == 0, "SET_TX_MODE to poll should succeed");

    /* 设置无效模式值应失败 */
    mode = 2;
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_SET_TX_MODE, &mode);
    TEST_ASSERT(ret == -EINVAL, "SET_TX_MODE with invalid value should fail");

    /* 重复设置相同模式应无操作 */
    mode = 0;
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_SET_TX_MODE, &mode);
    TEST_ASSERT(ret == 0, "SET_TX_MODE to same mode should succeed");

    uart_test_close(dev);
    return 0;
}
#endif /* CONFIG_UART_INTERRUPT_TX */

/**
 * @brief 测试 ioctl 参数校验
 *
 * 验证各种 ioctl 命令在传入 NULL 参数时返回 -EINVAL。
 */
static int test_uart_ioctl_param_validation(void)
{
    mk_chardev_t *dev;
    int ret;

    ret = uart_test_open(&dev);
    if (ret < 0)
    {
        return 0;
    }

    /* SET_BAUDRATE with NULL arg */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_SET_BAUDRATE, NULL);
    TEST_ASSERT(ret == -EINVAL, "SET_BAUDRATE(NULL) should return -EINVAL");

    /* GET_BAUDRATE with NULL arg */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_BAUDRATE, NULL);
    TEST_ASSERT(ret == -EINVAL, "GET_BAUDRATE(NULL) should return -EINVAL");

    /* SET_CONFIG with NULL arg */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_SET_CONFIG, NULL);
    TEST_ASSERT(ret == -EINVAL, "SET_CONFIG(NULL) should return -EINVAL");

    /* GET_CONFIG with NULL arg */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_CONFIG, NULL);
    TEST_ASSERT(ret == -EINVAL, "GET_CONFIG(NULL) should return -EINVAL");

    /* GET_BUF_INFO with NULL arg */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_BUF_INFO, NULL);
    TEST_ASSERT(ret == -EINVAL, "GET_BUF_INFO(NULL) should return -EINVAL");

#if IS_ENABLED(CONFIG_UART_INTERRUPT_TX)
    /* SET_TX_MODE with NULL arg */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_SET_TX_MODE, NULL);
    TEST_ASSERT(ret == -EINVAL, "SET_TX_MODE(NULL) should return -EINVAL");

    /* GET_TX_MODE with NULL arg */
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_TX_MODE, NULL);
    TEST_ASSERT(ret == -EINVAL, "GET_TX_MODE(NULL) should return -EINVAL");
#endif

    /* 无效的 ioctl 命令 */
    ret = mk_chardev_ioctl(dev, 0xFF, NULL);
    TEST_ASSERT(ret == -ENOSYS, "unknown ioctl should return -ENOSYS");

    uart_test_close(dev);
    return 0;
}

/**
 * @brief 测试 poll 操作
 *
 * 验证 uart_poll 返回合理的 revents 位掩码。
 */
static int test_uart_poll(void)
{
    mk_chardev_t *dev;
    int ret;

    ret = uart_test_open(&dev);
    if (ret < 0)
    {
        return 0;
    }

    /*
     * POLLOUT: 默认轮询模式下应始终就绪。
     * POLLIN: 上电后无外部数据，应不就绪。
     */
    {
        int revents = mk_chardev_poll(dev, POLLIN | POLLOUT);
        TEST_ASSERT((revents & POLLOUT) != 0, "POLLOUT should be ready in poll mode");
        /* POLLIN 取决于是否有外部串口数据到达，不强制断言 */
        (void)revents;
    }

    /* 仅检查 POLLIN */
    {
        int revents = mk_chardev_poll(dev, POLLIN);
        TEST_ASSERT((revents & POLLERR) == 0, "poll should not return POLLERR");
        (void)revents;
    }

    /* 仅检查 POLLOUT */
    {
        int revents = mk_chardev_poll(dev, POLLOUT);
        TEST_ASSERT((revents & POLLOUT) != 0, "POLLOUT alone should be ready");
    }

    uart_test_close(dev);
    return 0;
}

/**
 * @brief 测试配置在 close/reopen 后保持
 *
 * 验证 uart_hw_init 在重新打开时恢复上次保存的配置而非默认值。
 */
static int test_uart_config_persist_after_reopen(void)
{
    mk_chardev_t *dev;
    uint32_t baud;
    int ret;

    /* 首次打开 */
    dev = mk_chardev_find(TEST_UART_DEV);
    TEST_ASSERT(dev != NULL, "uart0 should be registered");

    ret = mk_chardev_open(dev, O_NONBLOCK);
    TEST_ASSERT(ret == 0, "first open should succeed");

    /* 修改波特率 */
    baud = 57600;
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_SET_BAUDRATE, &baud);
    TEST_ASSERT(ret == 0, "SET_BAUDRATE to 57600 should succeed");

    /* 关闭设备 */
    ret = mk_chardev_close(dev);
    TEST_ASSERT(ret == 0, "close should succeed");

    /* 重新打开 */
    ret = mk_chardev_open(dev, O_NONBLOCK);
    TEST_ASSERT(ret == 0, "reopen should succeed");

    /* 验证波特率是否为上次设置的值 */
    baud = 0;
    ret = mk_chardev_ioctl(dev, MK_UART_IOC_GET_BAUDRATE, &baud);
    TEST_ASSERT(ret == 0, "GET_BAUDRATE after reopen should succeed");
    TEST_ASSERT(baud == 57600, "baudrate should persist (57600) after reopen");

    /* 恢复默认 */
    baud = 115200;
    mk_chardev_ioctl(dev, MK_UART_IOC_SET_BAUDRATE, &baud);
    mk_chardev_close(dev);
    mk_chardev_put(dev);

    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t uart_tests[] = {
    {"uart_open_close",                  test_uart_open_close},
    {"uart_baudrate_config",             test_uart_baudrate_config},
    {"uart_full_config",                 test_uart_full_config},
    {"uart_buffer_info",                 test_uart_buffer_info},
    {"uart_flush_rx",                    test_uart_flush_rx},
#if IS_ENABLED(CONFIG_UART_INTERRUPT_TX)
    {"uart_tx_mode",                     test_uart_tx_mode},
#endif
    {"uart_ioctl_param_validation",      test_uart_ioctl_param_validation},
    {"uart_poll",                        test_uart_poll},
    {"uart_config_persist_after_reopen", test_uart_config_persist_after_reopen},
};

test_suite_t uart_test_suite = {
    .name  = "uart",
    .tests = uart_tests,
    .count = ARRARY_LEN(uart_tests),
};
