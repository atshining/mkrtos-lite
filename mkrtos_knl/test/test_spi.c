/**
 * @file test_spi.c
 * @author ATShining (1358745329@qq.com)
 * @brief SPI 子系统测试套件 — Mock 驱动 + 核心功能测试
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <test.h>
#include <spi_core.h>
#include <chardev.h>
#include <string.h>
#include <err.h>
#include <fcntl.h>
#include <poll.h>
#include <mutex.h>

/* ================================================================
 * Mock SPI 驱动
 * ================================================================ */

/** Mock 总线最近一次传输的 TX/RX 缓冲区（loopback 验证用） */
static uint8_t mock_tx_buf[256];
static uint8_t mock_rx_buf[256];
static size_t  mock_last_len;
static mk_spi_config_t mock_saved_config;

static int mock_init(mk_spi_bus_t *bus)
{
    (void)bus;
    return 0;
}

static void mock_deinit(mk_spi_bus_t *bus)
{
    (void)bus;
}

static int mock_configure(mk_spi_bus_t *bus, const mk_spi_config_t *cfg)
{
    (void)bus;
    if (!cfg)
    {
        return -EINVAL;
    }
    mock_saved_config = *cfg;
    return 0;
}

/**
 * @brief Mock 轮询传输 — loopback：TX 数据复制到 RX 缓冲区
 */
static int mock_transfer_poll(mk_spi_bus_t *bus, const uint8_t *tx,
                               uint8_t *rx, size_t len)
{
    size_t i;

    (void)bus;

    if (len > sizeof(mock_tx_buf))
    {
        len = sizeof(mock_tx_buf);
    }

    /* 记录 TX 数据 */
    if (tx)
    {
        memcpy(mock_tx_buf, tx, len);
    }
    else
    {
        memset(mock_tx_buf, 0xFF, len);
    }

    /* 模拟 loopback：TX 数据作为 RX 数据返回 */
    for (i = 0; i < len; i++)
    {
        uint8_t byte = tx ? tx[i] : 0xFF;
        mock_rx_buf[i] = byte;
        if (rx)
        {
            rx[i] = byte;
        }
    }

    mock_last_len = len;
    return (int)len;
}

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)

static int mock_transfer_start(mk_spi_bus_t *bus)
{
    (void)bus;
    return 0;
}

static int mock_set_mode(mk_spi_bus_t *bus, int irq_mode)
{
    (void)bus;
    (void)irq_mode;
    return 0;
}

#endif /* CONFIG_SPI_INTERRUPT */

static const mk_spi_bus_ops_t mock_ops = {
    .init           = mock_init,
    .deinit         = mock_deinit,
    .configure      = mock_configure,
    .transfer_poll  = mock_transfer_poll,
#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    .transfer_start = mock_transfer_start,
    .set_mode       = mock_set_mode,
#else
    .transfer_start = NULL,
    .set_mode       = NULL,
#endif
};

/* Mock 总线消息队列池 */
#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
#define MOCK_RX_POOL_SIZE  (CONFIG_SPI_RX_BUF_SIZE * 1)
#define MOCK_TX_DONE_SIZE  (CONFIG_SPI_TX_DONE_QUEUE_SIZE * 1)
static uint8_t mock_rx_mq_pool[MOCK_RX_POOL_SIZE];
static uint8_t mock_tx_done_mq_pool[MOCK_TX_DONE_SIZE];
#endif

static mk_spi_bus_t mock_bus;

/**
 * @brief 全局一次性 Mock SPI 总线注册
 *
 * 与 test_chardev.c 中的 mock_dev 相同模式：
 * 在文件作用域注册一次，所有测试共享同一个总线实例。
 * 每个测试通过 mock_bus_reset() 重置传输状态。
 */
static int mock_bus_registered = 0;

/**
 * @brief 重置 Mock 总线状态（不重新注册）
 *
 * 每次测试前调用，清除传输缓冲区和状态标志。
 */
static void mock_bus_reset(void)
{
    memset(&mock_tx_buf, 0, sizeof(mock_tx_buf));
    memset(&mock_rx_buf, 0, sizeof(mock_rx_buf));
    mock_last_len = 0;

    /* 重置传输状态（不碰链表节点和其他已被注册的数据） */
    mock_bus.in_progress = FALSE;
    mock_bus.irq_mode = 0;
    mock_bus.cur_tx = NULL;
    mock_bus.cur_rx = NULL;
    mock_bus.cur_len = 0;
    mock_bus.cur_pos = 0;
    mock_bus.config.mode       = MK_SPI_MODE_MASTER;
    mock_bus.config.direction  = MK_SPI_DIR_2LINES;
    mock_bus.config.data_size  = MK_SPI_DATASIZE_8;
    mock_bus.config.cpol       = MK_SPI_CPOL_LOW;
    mock_bus.config.cpha       = MK_SPI_CPHA_1EDGE;
    mock_bus.config.first_bit  = MK_SPI_FIRSTBIT_MSB;
    mock_bus.config.prescaler  = MK_SPI_PRESCALER_256;
    mock_bus.config.nss        = MK_SPI_NSS_SOFT;
    mock_bus.config.crc_poly   = 0;

    mock_saved_config = mock_bus.config;
}

/**
 * @brief 确保 Mock 总线已注册（仅首次调用时注册）
 */
static void mock_bus_ensure_registered(void)
{
    if (!mock_bus_registered)
    {
        memset(&mock_bus, 0, sizeof(mock_bus));
        mock_bus.bus_id   = 99; /* 避免与真实总线冲突 */
        mock_bus.name     = "test_spi0";
        mock_bus.hw_base  = NULL;
        mock_bus.ops      = &mock_ops;
        mock_bus.config   = (mk_spi_config_t){
            .mode       = MK_SPI_MODE_MASTER,
            .direction  = MK_SPI_DIR_2LINES,
            .data_size  = MK_SPI_DATASIZE_8,
            .cpol       = MK_SPI_CPOL_LOW,
            .cpha       = MK_SPI_CPHA_1EDGE,
            .first_bit  = MK_SPI_FIRSTBIT_MSB,
            .prescaler  = MK_SPI_PRESCALER_256,
            .nss        = MK_SPI_NSS_SOFT,
            .crc_poly   = 0,
        };

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
        (void)mk_mq_init(&mock_bus.rx_mq, mock_rx_mq_pool,
                      sizeof(mock_rx_mq_pool), CONFIG_SPI_RX_BUF_SIZE, 1);
        (void)mk_mq_init(&mock_bus.tx_done_mq, mock_tx_done_mq_pool,
                      sizeof(mock_tx_done_mq_pool),
                      CONFIG_SPI_TX_DONE_QUEUE_SIZE, 1);
#endif

        mock_saved_config = mock_bus.config;
        mk_spi_bus_register(&mock_bus);
        mock_bus_registered = 1;
    }

    mock_bus_reset();
}

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 测试总线注册与查找
 */
static int test_spi_bus_register_find(void)
{
    mk_spi_bus_t *found;
    int ret;

    mock_bus_ensure_registered();

    /* 按 bus_id 查找 */
    found = mk_spi_bus_find(99);
    TEST_ASSERT(found == &mock_bus,
                "mk_spi_bus_find should return the registered bus");

    /* 按名称查找 */
    found = mk_spi_bus_find_by_name("test_spi0");
    TEST_ASSERT(found == &mock_bus,
                "mk_spi_bus_find_by_name should return the registered bus");

    /* 查找不存在的总线 */
    found = mk_spi_bus_find(999);
    TEST_ASSERT(found == NULL,
                "mk_spi_bus_find should return NULL for unknown bus_id");

    found = mk_spi_bus_find_by_name("nonexistent");
    TEST_ASSERT(found == NULL,
                "mk_spi_bus_find_by_name should return NULL for unknown name");

    /* 重复注册应失败 */
    {
        mk_spi_bus_t dup_bus;
        memset(&dup_bus, 0, sizeof(dup_bus));
        dup_bus.bus_id = 99;
        dup_bus.name   = "test_spi_dup";
        dup_bus.ops    = &mock_ops;
        ret = mk_spi_bus_register(&dup_bus);
        TEST_ASSERT(ret == -EEXIST,
                    "duplicate bus_id registration should fail");
    }

    return 0;
}

/**
 * @brief 测试注册参数校验
 */
static int test_spi_bus_register_null(void)
{
    int ret;

    mock_bus_ensure_registered();

    /* NULL 总线 */
    ret = mk_spi_bus_register(NULL);
    TEST_ASSERT(ret == -EINVAL, "mk_spi_bus_register(NULL) should return -EINVAL");

    /* 无名称总线 */
    {
        mk_spi_bus_t no_name;
        memset(&no_name, 0, sizeof(no_name));
        no_name.bus_id = 100;
        no_name.name   = NULL;
        no_name.ops    = &mock_ops;
        ret = mk_spi_bus_register(&no_name);
        TEST_ASSERT(ret == -EINVAL,
                    "mk_spi_bus_register(no name) should return -EINVAL");
    }

    /* 无 ops 总线 */
    {
        mk_spi_bus_t no_ops;
        memset(&no_ops, 0, sizeof(no_ops));
        no_ops.bus_id = 101;
        no_ops.name   = "no_ops";
        no_ops.ops    = NULL;
        ret = mk_spi_bus_register(&no_ops);
        TEST_ASSERT(ret == -EINVAL,
                    "mk_spi_bus_register(no ops) should return -EINVAL");
    }

    return 0;
}

/**
 * @brief 测试 chardev 集成
 */
static int test_spi_chardev_integration(void)
{
    mk_chardev_t *cdev;

    mock_bus_ensure_registered();

    /* 验证 chardev 已自动注册 */
    cdev = mk_chardev_find("test_spi0");
    TEST_ASSERT(cdev != NULL, "mk_chardev_find should find test_spi0");
    TEST_ASSERT(cdev == &mock_bus.dev,
                "chardev should be the embedded dev");

    /* 验证 chardev priv 指向总线 */
    TEST_ASSERT(cdev->priv == &mock_bus,
                "chardev priv should point to spi_bus");

    return 0;
}

/**
 * @brief 测试阻塞 write/read
 */
static int test_spi_write_read_blocking(void)
{
    const uint8_t tx_data[] = "Hello SPI!";
    uint8_t rx_buf[32];
    int ret;

    mock_bus_ensure_registered();

    /* 打开设备 */
    ret = mk_chardev_open(&mock_bus.dev, 0);
    TEST_ASSERT(ret == 0, "mk_chardev_open should succeed");

    /* 写数据（纯发送） */
    ret = mk_chardev_write(&mock_bus.dev, tx_data, 10, 0);
    TEST_ASSERT(ret == 10, "mk_chardev_write should write all bytes");

    /* 验证 mock 记录了 TX 数据 */
    TEST_ASSERT(memcmp(mock_tx_buf, tx_data, 10) == 0,
                "mock should have received TX data");

    /* 读数据（loopback — 发送的 0xFF 被 mock 作为 RX 返回） */
    memset(rx_buf, 0, sizeof(rx_buf));
    ret = mk_chardev_read(&mock_bus.dev, rx_buf, 10, 0);
    TEST_ASSERT(ret == 10, "mk_chardev_read should read requested bytes");

    /* 验证 loopback 数据：read 传 NULL tx，mock 用 0xFF 填充并 loopback */
    {
        int i;
        for (i = 0; i < 10; i++)
        {
            TEST_ASSERT(rx_buf[i] == 0xFF,
                        "loopback should return 0xFF for NULL tx");
        }
    }

    /* 关闭设备 */
    ret = mk_chardev_close(&mock_bus.dev);
    TEST_ASSERT(ret == 0, "mk_chardev_close should succeed");

    return 0;
}

/**
 * @brief 测试非阻塞模式
 */
static int test_spi_write_read_nonblocking(void)
{
    const uint8_t tx_data[] = "NonBlock";
    int ret;

    mock_bus_ensure_registered();

    /* 以非阻塞模式打开 */
    ret = mk_chardev_open(&mock_bus.dev, O_NONBLOCK);
    TEST_ASSERT(ret == 0, "mk_chardev_open O_NONBLOCK should succeed");

    /* 非阻塞写 — 轮询模式 mock 立即完成 */
    ret = mk_chardev_write(&mock_bus.dev, tx_data, 8, O_NONBLOCK);
    TEST_ASSERT(ret == 8,
                "mk_chardev_write nonblocking should write all bytes in poll mode");

    /* 关闭设备 */
    ret = mk_chardev_close(&mock_bus.dev);
    TEST_ASSERT(ret == 0, "mk_chardev_close should succeed");

    return 0;
}

/**
 * @brief 测试 MK_SPI_IOC_SET_CONFIG / MK_SPI_IOC_GET_CONFIG
 */
static int test_spi_ioctl_set_get_config(void)
{
    mk_spi_config_t cfg;
    mk_spi_config_t get_cfg;
    int ret;

    mock_bus_ensure_registered();

    /* 准备新配置 */
    cfg = mock_bus.config;
    cfg.prescaler = MK_SPI_PRESCALER_8;
    cfg.cpol      = MK_SPI_CPOL_HIGH;
    cfg.cpha      = MK_SPI_CPHA_2EDGE;

    /* 设置配置 */
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_CONFIG, &cfg);
    TEST_ASSERT(ret == 0, "MK_SPI_IOC_SET_CONFIG should succeed");

    /* 获取配置并验证 */
    memset(&get_cfg, 0, sizeof(get_cfg));
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_GET_CONFIG, &get_cfg);
    TEST_ASSERT(ret == 0, "MK_SPI_IOC_GET_CONFIG should succeed");

    TEST_ASSERT(get_cfg.prescaler == cfg.prescaler,
                "prescaler should round-trip");
    TEST_ASSERT(get_cfg.cpol == cfg.cpol,
                "cpol should round-trip");
    TEST_ASSERT(get_cfg.cpha == cfg.cpha,
                "cpha should round-trip");
    TEST_ASSERT(get_cfg.mode == cfg.mode,
                "mode should round-trip");

    /* NULL arg 应失败 */
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_CONFIG, NULL);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_SET_CONFIG(NULL) should return -EINVAL");

    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_GET_CONFIG, NULL);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_GET_CONFIG(NULL) should return -EINVAL");

    return 0;
}

/**
 * @brief 测试 MK_SPI_IOC_TRANSFER 全双工传输
 */
static int test_spi_ioctl_transfer(void)
{
    const uint8_t tx_data[] = "FULLDUPLEX";
    uint8_t rx_buf[16];
    mk_spi_transfer_t xfer;
    int ret;

    mock_bus_ensure_registered();

    /* 打开设备 */
    ret = mk_chardev_open(&mock_bus.dev, 0);
    TEST_ASSERT(ret == 0, "mk_chardev_open should succeed");

    /* 准备全双工传输 */
    memset(rx_buf, 0, sizeof(rx_buf));
    xfer.tx_buf = tx_data;
    xfer.rx_buf = rx_buf;
    xfer.len    = 10;

    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == 10,
                "MK_SPI_IOC_TRANSFER should transfer all bytes");

    /* 验证 loopback 数据匹配 */
    TEST_ASSERT(memcmp(rx_buf, tx_data, 10) == 0,
                "full-duplex transfer should loopback TX to RX");

    /* 关闭设备 */
    ret = mk_chardev_close(&mock_bus.dev);
    TEST_ASSERT(ret == 0, "mk_chardev_close should succeed");

    return 0;
}

/**
 * @brief 测试 MK_SPI_IOC_GET_BUS_INFO
 */
static int test_spi_ioctl_get_bus_info(void)
{
    mk_spi_bus_info_t info;
    int ret;

    mock_bus_ensure_registered();

    /* 获取总线信息 */
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_GET_BUS_INFO, &info);
    TEST_ASSERT(ret == 0, "MK_SPI_IOC_GET_BUS_INFO should succeed");
    TEST_ASSERT(!info.is_busy,
                "bus should not be busy when idle");
    TEST_ASSERT(info.irq_enabled == 0,
                "default irq_mode should be 0 (polling)");

    /* NULL arg 应失败 */
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_GET_BUS_INFO, NULL);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_GET_BUS_INFO(NULL) should return -EINVAL");

    return 0;
}

/**
 * @brief 测试 MK_SPI_IOC_SET_MODE / MK_SPI_IOC_GET_MODE（中断模式切换）
 */
static int test_spi_ioctl_set_get_mode(void)
{
    int mode;
    int ret;

    mock_bus_ensure_registered();

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    /* 切换到中断模式 */
    mode = 1;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_MODE, &mode);
    TEST_ASSERT(ret == 0, "MK_SPI_IOC_SET_MODE to interrupt should succeed");

    /* 获取确认 */
    mode = 0;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_GET_MODE, &mode);
    TEST_ASSERT(ret == 0, "MK_SPI_IOC_GET_MODE should succeed");
    TEST_ASSERT(mode == 1, "mode should be 1 (interrupt) after set");

    /* 切换回轮询模式 */
    mode = 0;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_MODE, &mode);
    TEST_ASSERT(ret == 0, "MK_SPI_IOC_SET_MODE to polling should succeed");

    /* 获取确认 */
    mode = 1;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_GET_MODE, &mode);
    TEST_ASSERT(ret == 0, "MK_SPI_IOC_GET_MODE should succeed");
    TEST_ASSERT(mode == 0, "mode should be 0 (polling) after set");

    /* 无效模式值 */
    mode = 2;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_MODE, &mode);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_SET_MODE(2) should return -EINVAL");
#else
    /* 中断未启用时应返回 -ENOSYS */
    mode = 1;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_MODE, &mode);
    TEST_ASSERT(ret == -ENOSYS,
                "MK_SPI_IOC_SET_MODE should return -ENOSYS without CONFIG_SPI_INTERRUPT");
#endif

    /* NULL arg 应失败 */
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_MODE, NULL);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_SET_MODE(NULL) should return -EINVAL");

    return 0;
}

/**
 * @brief 测试 MK_SPI_IOC_SET_SPEED / MK_SPI_IOC_GET_SPEED
 */
static int test_spi_ioctl_set_get_speed(void)
{
    uint16_t prescaler;
    int ret;

    mock_bus_ensure_registered();

    /* 设置速度 */
    prescaler = MK_SPI_PRESCALER_4;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_SPEED, &prescaler);
    TEST_ASSERT(ret == 0, "MK_SPI_IOC_SET_SPEED should succeed");

    /* 获取确认 */
    prescaler = 0;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_GET_SPEED, &prescaler);
    TEST_ASSERT(ret == 0, "MK_SPI_IOC_GET_SPEED should succeed");
    TEST_ASSERT(prescaler == MK_SPI_PRESCALER_4,
                "prescaler should round-trip via speed ioctl");

    /* NULL arg 应失败 */
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_SPEED, NULL);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_SET_SPEED(NULL) should return -EINVAL");

    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_GET_SPEED, NULL);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_GET_SPEED(NULL) should return -EINVAL");

    return 0;
}

/**
 * @brief 测试未知 ioctl 命令
 */
static int test_spi_ioctl_unknown_command(void)
{
    int ret;

    mock_bus_ensure_registered();

    ret = mk_chardev_ioctl(&mock_bus.dev, 0xFF, NULL);
    TEST_ASSERT(ret == -ENOSYS,
                "unknown ioctl command should return -ENOSYS");

    return 0;
}

/**
 * @brief 测试参数校验
 */
static int test_spi_param_validation(void)
{
    const uint8_t tx_data[] = "test";
    uint8_t rx_buf[4];
    mk_spi_transfer_t xfer;
    int ret;

    mock_bus_ensure_registered();

    /* NULL bus 传输 */
    ret = mk_spi_transfer(NULL, tx_data, NULL, 4, 0);
    TEST_ASSERT(ret == -EINVAL,
                "mk_spi_transfer(NULL bus) should return -EINVAL");

    /* 零长度传输 */
    ret = mk_spi_transfer(&mock_bus, tx_data, NULL, 0, 0);
    TEST_ASSERT(ret == -EINVAL,
                "mk_spi_transfer(len=0) should return -EINVAL");

    /* tx 和 rx 均为 NULL */
    ret = mk_spi_transfer(&mock_bus, NULL, NULL, 4, 0);
    TEST_ASSERT(ret == -EINVAL,
                "mk_spi_transfer(tx=NULL,rx=NULL) should return -EINVAL");

    /* NULL 名称查找 */
    {
        mk_spi_bus_t *found = mk_spi_bus_find_by_name(NULL);
        TEST_ASSERT(found == NULL,
                    "mk_spi_bus_find_by_name(NULL) should return NULL");
    }

    /* MK_SPI_IOC_TRANSFER NULL arg */
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_TRANSFER, NULL);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_TRANSFER(NULL) should return -EINVAL");

    /* MK_SPI_IOC_TRANSFER len=0 */
    memset(&xfer, 0, sizeof(xfer));
    xfer.tx_buf = tx_data;
    xfer.rx_buf = rx_buf;
    xfer.len    = 0;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_TRANSFER(len=0) should return -EINVAL");

    return 0;
}

/**
 * @brief 测试并发传输保护
 */
static int test_spi_concurrent_access(void)
{
    const uint8_t tx_data[] = "concurrent";
    int ret;

    mock_bus_ensure_registered();

    /* 先占住传输锁，模拟并发场景 */
    mk_mutex_lock(&mock_bus.lock);

    /* 非阻塞并发传输应返回 -EAGAIN */
    ret = mk_spi_transfer(&mock_bus, tx_data, NULL, 8, O_NONBLOCK);
    TEST_ASSERT(ret == -EAGAIN,
                "nonblocking concurrent transfer should return -EAGAIN");

    /* 释放锁 */
    mk_mutex_unlock(&mock_bus.lock);

    /* 释放后应可正常传输 */
    ret = mk_spi_transfer(&mock_bus, tx_data, NULL, 8, 0);
    TEST_ASSERT(ret == 8,
                "transfer should succeed after mk_mutex_unlock");

    return 0;
}

/**
 * @brief 测试重复名称注册（不同 bus_id，同名）
 */
static int test_spi_duplicate_name(void)
{
    mk_spi_bus_t dup_bus;
    int ret;

    mock_bus_ensure_registered();

    /* 注册相同名称但不同 bus_id 的总线应失败 */
    memset(&dup_bus, 0, sizeof(dup_bus));
    dup_bus.bus_id = 200;
    dup_bus.name   = "test_spi0"; /* 与 mock_bus 同名 */
    dup_bus.ops    = &mock_ops;
    ret = mk_spi_bus_register(&dup_bus);
    TEST_ASSERT(ret == -EEXIST,
                "duplicate name registration should fail");

    return 0;
}

/**
 * @brief 测试 MK_SPI_IOC_SET_CONFIG 拒绝非主模式
 */
static int test_spi_config_reject_slave_mode(void)
{
    mk_spi_config_t cfg;
    int ret;

    mock_bus_ensure_registered();

    /* 准备从机模式配置 */
    cfg = mock_bus.config;
    cfg.mode = 0x0000; /* SPI_Mode_Slave，非 0x0104 */

    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_CONFIG, &cfg);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_SET_CONFIG should reject non-master mode");

    return 0;
}

/**
 * @brief 测试 ioctl 在锁占用时拒绝配置/模式修改（mutex 保护）
 */
static int test_spi_ioctl_in_progress(void)
{
    mk_spi_config_t cfg;
    uint8_t tx_buf[4];
    int mode;
    int ret;

    mock_bus_ensure_registered();

    /* 占用 mutex 模拟传输中 */
    mk_mutex_lock(&mock_bus.lock);

    /* SET_CONFIG 在锁占用时应失败 */
    cfg = mock_bus.config;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_CONFIG, &cfg);
    TEST_ASSERT(ret == -EBUSY,
                "MK_SPI_IOC_SET_CONFIG should return -EBUSY when locked");

    /* 非阻塞 TRANSFER 在锁占用时返回 -EAGAIN */
    ret = mk_spi_transfer(&mock_bus, tx_buf, NULL, 4, O_NONBLOCK);
    TEST_ASSERT(ret == -EAGAIN,
                "nonblocking transfer should return -EAGAIN when locked");

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    mode = 1;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_MODE, &mode);
    TEST_ASSERT(ret == -EBUSY,
                "MK_SPI_IOC_SET_MODE should return -EBUSY when locked");
#else
    (void)mode;
#endif

    /* 释放锁后应可正常操作 */
    mk_mutex_unlock(&mock_bus.lock);
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_CONFIG, &cfg);
    TEST_ASSERT(ret == 0,
                "MK_SPI_IOC_SET_CONFIG should succeed after mk_mutex_unlock");

    return 0;
}

/**
 * @brief 测试 MK_SPI_IOC_TRANSFER 参数校验
 */
static int test_spi_transfer_ioctl_validation(void)
{
    const uint8_t tx_data[] = "test";
    uint8_t rx_buf[4];
    mk_spi_transfer_t xfer;
    int ret;

    mock_bus_ensure_registered();

    /* both tx_buf and rx_buf NULL 应失败 */
    memset(&xfer, 0, sizeof(xfer));
    xfer.tx_buf = NULL;
    xfer.rx_buf = NULL;
    xfer.len    = 4;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_TRANSFER with both buffers NULL should return -EINVAL");

    /* len=0 应失败 */
    xfer.tx_buf = tx_data;
    xfer.rx_buf = rx_buf;
    xfer.len    = 0;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == -EINVAL,
                "MK_SPI_IOC_TRANSFER with len=0 should return -EINVAL");

    return 0;
}

/**
 * @brief 测试 16 位数据模式长度校验
 */
static int test_spi_16bit_data_validation(void)
{
    const uint8_t tx_data[3] = {1, 2, 3};
    uint8_t rx_buf[4];
    mk_spi_config_t cfg;
    int ret;

    mock_bus_ensure_registered();

    /* 切换到 16 位数据模式 */
    cfg = mock_bus.config;
    cfg.data_size = MK_SPI_DATASIZE_16;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_CONFIG, &cfg);
    TEST_ASSERT(ret == 0, "set 16-bit data size should succeed");

    /* 奇数长度应失败 */
    ret = mk_spi_transfer(&mock_bus, tx_data, NULL, 3, 0);
    TEST_ASSERT(ret == -EINVAL,
                "mk_spi_transfer with odd length in 16-bit mode should return -EINVAL");

    /* 偶数长度应成功 */
    ret = mk_spi_transfer(&mock_bus, tx_data, rx_buf, 2, 0);
    TEST_ASSERT(ret == 2,
                "mk_spi_transfer with even length in 16-bit mode should succeed");

    /* 恢复 8 位模式 */
    cfg.data_size = 0x0000; /* SPI_DataSize_8b */
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_SPI_IOC_SET_CONFIG, &cfg);
    TEST_ASSERT(ret == 0, "restore 8-bit data size should succeed");

    return 0;
}

/**
 * @brief 测试 poll 操作（POLLOUT / POLLIN / POLLERR）
 */
static int test_spi_poll(void)
{
    int revents;

    mock_bus_ensure_registered();

    /* 总线空闲时 POLLOUT 应就绪 */
    revents = mk_chardev_poll(&mock_bus.dev, POLLOUT);
    TEST_ASSERT(revents & POLLOUT,
                "POLLOUT should be ready when bus is idle");

    /* 总线忙时 POLLOUT 不应就绪 */
    mock_bus.in_progress = TRUE;
    revents = mk_chardev_poll(&mock_bus.dev, POLLOUT);
    TEST_ASSERT(!(revents & POLLOUT),
                "POLLOUT should NOT be ready when bus is busy");
    mock_bus.in_progress = FALSE;

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    /* 中断模式：无 RX 数据时 POLLIN 不应就绪 */
    revents = mk_chardev_poll(&mock_bus.dev, POLLIN);
    TEST_ASSERT(!(revents & POLLIN),
                "POLLIN should NOT be ready without RX data");

    /* 手动放入 RX 数据，POLLIN 应就绪 */
    {
        uint8_t dummy = 0xAA;
        mk_mq_send_from_isr(&mock_bus.rx_mq, &dummy);
    }
    revents = mk_chardev_poll(&mock_bus.dev, POLLIN);
    TEST_ASSERT(revents & POLLIN,
                "POLLIN should be ready when rx_mq has data");
#else
    /* 轮询模式：总线空闲即 POLLIN 就绪 */
    revents = mk_chardev_poll(&mock_bus.dev, POLLIN);
    TEST_ASSERT(revents & POLLIN,
                "POLLIN should be ready when bus is idle (poll mode)");

    /* 总线忙时 POLLIN 不应就绪 */
    mock_bus.in_progress = TRUE;
    revents = mk_chardev_poll(&mock_bus.dev, POLLIN);
    TEST_ASSERT(!(revents & POLLIN),
                "POLLIN should NOT be ready when bus is busy (poll mode)");
    mock_bus.in_progress = FALSE;
#endif

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    /* 清理：消费 POLLIN 测试中注入的 RX 数据，避免影响后续测试 */
    {
        uint8_t drain;
        while (mk_mq_recv_timeout_ns(&mock_bus.rx_mq, &drain, 0) > 0)
        {
        }
    }
#endif

    return 0;
}

/**
 * @brief 测试 chardev open 错误路径
 */
static int test_spi_open_error_paths(void)
{
    int ret;

    mock_bus_ensure_registered();

    /* 临时移除 ops->init 模拟错误路径 */
    {
        const mk_spi_bus_ops_t *saved = mock_bus.ops;
        mk_spi_bus_ops_t bad_ops = *saved;

        bad_ops.init = NULL;
        mock_bus.ops = &bad_ops;      /* 临时指向局部副本 */

        ret = mk_chardev_open(&mock_bus.dev, 0);
        TEST_ASSERT(ret == -EINVAL,
                    "mk_chardev_open should fail when ops->init is NULL");

        mock_bus.ops = saved;         /* 恢复为静态常量指针 */
    }

    /* 正常打开应该成功（恢复后） */
    ret = mk_chardev_open(&mock_bus.dev, 0);
    TEST_ASSERT(ret == 0,
                "mk_chardev_open should succeed after restoring ops");

    ret = mk_chardev_close(&mock_bus.dev);
    TEST_ASSERT(ret == 0, "mk_chardev_close should succeed");

    return 0;
}

/**
 * @brief 测试默认配置
 */
static int test_spi_default_config(void)
{
    mock_bus_ensure_registered();

    TEST_ASSERT(mock_bus.config.mode == MK_SPI_MODE_MASTER,
                "default mode should be Master");
    TEST_ASSERT(mock_bus.config.data_size == MK_SPI_DATASIZE_8,
                "default data_size should be 8b");
    TEST_ASSERT(mock_bus.config.first_bit == MK_SPI_FIRSTBIT_MSB,
                "default first_bit should be MSB");
    TEST_ASSERT(mock_bus.config.cpol == MK_SPI_CPOL_LOW,
                "default cpol should be Low");
    TEST_ASSERT(mock_bus.config.cpha == MK_SPI_CPHA_1EDGE,
                "default cpha should be 1Edge");
    TEST_ASSERT(mock_bus.config.nss == MK_SPI_NSS_SOFT,
                "default nss should be Soft");
    TEST_ASSERT(mock_bus.config.prescaler == MK_SPI_PRESCALER_256,
                "default prescaler should be 256");
    TEST_ASSERT(!mock_bus.in_progress,
                "default in_progress should be FALSE");
    TEST_ASSERT(mock_bus.irq_mode == 0,
                "default irq_mode should be 0 (polling)");

    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t spi_tests[] = {
    {"spi_bus_register_find",    test_spi_bus_register_find},
    {"spi_bus_register_null",    test_spi_bus_register_null},
    {"spi_duplicate_name",       test_spi_duplicate_name},
    {"spi_chardev_integration",  test_spi_chardev_integration},
    {"spi_write_read_blocking",  test_spi_write_read_blocking},
    {"spi_write_read_nonblocking", test_spi_write_read_nonblocking},
    {"spi_ioctl_set_get_config", test_spi_ioctl_set_get_config},
    {"spi_config_reject_slave",  test_spi_config_reject_slave_mode},
    {"spi_ioctl_in_progress",    test_spi_ioctl_in_progress},
    {"spi_ioctl_transfer",       test_spi_ioctl_transfer},
    {"spi_transfer_ioctl_valid", test_spi_transfer_ioctl_validation},
    {"spi_16bit_data_valid",     test_spi_16bit_data_validation},
    {"spi_poll",                 test_spi_poll},
    {"spi_open_error_paths",     test_spi_open_error_paths},
    {"spi_ioctl_get_bus_info",   test_spi_ioctl_get_bus_info},
    {"spi_ioctl_set_get_mode",   test_spi_ioctl_set_get_mode},
    {"spi_ioctl_set_get_speed",  test_spi_ioctl_set_get_speed},
    {"spi_ioctl_unknown_command",test_spi_ioctl_unknown_command},
    {"spi_param_validation",     test_spi_param_validation},
    {"spi_concurrent_access",    test_spi_concurrent_access},
    {"spi_default_config",       test_spi_default_config},
};

test_suite_t spi_test_suite = {
    .name = "spi",
    .tests = spi_tests,
    .count = ARRARY_LEN(spi_tests),
};
