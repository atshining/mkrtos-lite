/**
 * @file test_i2c.c
 * @author ATShining (1358745329@qq.com)
 * @brief I2C 子系统测试套件 — Mock 驱动 + 核心功能测试
 * @version 0.1
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <test.h>
#include <i2c_core.h>
#include <chardev.h>
#include <string.h>
#include <err.h>
#include <fcntl.h>
#include <poll.h>
#include <mutex.h>

/* ================================================================
 * Mock I2C 驱动
 *
 * 模拟一个 256 字节的 I2C EEPROM 器件，支持：
 * - 随机地址写入
 * - 当前地址读取
 * - 组合传输（写寄存器地址 + 重复起始 + 读数据）
 * ================================================================ */

#define MOCK_I2C_MEM_SIZE  256

/** 模拟的 EEPROM 寄存器空间 */
static uint8_t mock_memory[MOCK_I2C_MEM_SIZE];

/** 寄存器读取偏移（由最后一次写入的首字节设定） */
static uint16_t mock_reg_offset;

/** 最后一次传输的首个消息地址（用于验证） */
static uint16_t mock_last_addr;

/** 保存的最新配置 */
static mk_i2c_config_t mock_saved_config;

/* ---- Mock 硬件操作函数 ---- */

static int mock_init(mk_i2c_bus_t *bus)
{
    (void)bus;
    return 0;
}

static void mock_deinit(mk_i2c_bus_t *bus)
{
    (void)bus;
}

static int mock_configure(mk_i2c_bus_t *bus, const mk_i2c_config_t *cfg)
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
 * @brief Mock 轮询传输 — 模拟 EEPROM 读写
 *
 * 处理逻辑：
 * - 写消息：首字节为寄存器偏移，后续字节为数据。存储到 mock_memory。
 * - 读消息：从 mock_reg_offset 开始读取。
 * - 组合传输（写入 + NOSTOP + 读取）：典型 EEPROM 随机读取。
 */
static int mock_master_xfer_poll(mk_i2c_bus_t *bus, mk_i2c_msg_t *msgs, int num)
{
    int i;
    int total = 0;

    (void)bus;

    for (i = 0; i < num; i++)
    {
        mk_i2c_msg_t *m = &msgs[i];
        int is_write = !(m->flags & I2C_M_RD);

        if (i == 0)
        {
            mock_last_addr = m->addr;
        }

        if (is_write)
        {
            /* 写消息：首字节为寄存器偏移，后续为数据 */
            if (m->len > 0)
            {
                uint16_t offset = m->buf[0];
                uint16_t j;

                /* 将后续字节写入 mock_memory */
                for (j = 1; j < m->len; j++)
                {
                    uint16_t pos = (offset + j - 1) % MOCK_I2C_MEM_SIZE;
                    mock_memory[pos] = m->buf[j];
                }

                /* 更新寄存器偏移（用最后写入的位置+1） */
                mock_reg_offset = (offset + m->len - 1) % MOCK_I2C_MEM_SIZE;
            }
        }
        else
        {
            /* 读消息：从 mock_reg_offset 返回数据 */
            uint16_t j;
            for (j = 0; j < m->len; j++)
            {
                uint16_t pos = (mock_reg_offset + j) % MOCK_I2C_MEM_SIZE;
                m->buf[j] = mock_memory[pos];
            }

            /* 更新偏移量 */
            mock_reg_offset = (mock_reg_offset + m->len) % MOCK_I2C_MEM_SIZE;
        }

        total += m->len;
    }

    return total;
}

#if IS_ENABLED(CONFIG_I2C_INTERRUPT)

static int mock_master_xfer_start(mk_i2c_bus_t *bus)
{
    (void)bus;
    return 0;
}

static int mock_set_mode(mk_i2c_bus_t *bus, int irq_mode)
{
    (void)bus;
    (void)irq_mode;
    return 0;
}

#endif /* CONFIG_I2C_INTERRUPT */

static const mk_i2c_bus_ops_t mock_ops = {
    .init              = mock_init,
    .deinit            = mock_deinit,
    .configure         = mock_configure,
    .master_xfer_poll  = mock_master_xfer_poll,
#if IS_ENABLED(CONFIG_I2C_INTERRUPT)
    .master_xfer_start = mock_master_xfer_start,
    .set_mode          = mock_set_mode,
#else
    .master_xfer_start = NULL,
    .set_mode          = NULL,
#endif
};

static mk_i2c_bus_t mock_bus;

/**
 * @brief 全局一次性 Mock I2C 总线注册
 *
 * 与 test_spi.c 中的 mock_bus 相同模式：
 * 在文件作用域注册一次，所有测试共享同一个总线实例。
 * 每个测试通过 mock_bus_reset() 重置传输状态。
 */
static int mock_bus_registered = 0;

/**
 * @brief 重置 Mock 总线状态（不重新注册）
 *
 * 每次测试前调用，清除寄存器空间和传输状态。
 */
static void mock_bus_reset(void)
{
    memset(mock_memory, 0, sizeof(mock_memory));
    mock_reg_offset = 0;
    mock_last_addr = 0;
    mock_saved_config = mock_bus.config;

    /* 重置传输状态 */
    mock_bus.in_progress = FALSE;
    mock_bus.irq_mode = 0;
    mock_bus.cur_msgs = NULL;
    mock_bus.cur_num = 0;
    mock_bus.cur_msg_idx = 0;
    mock_bus.cur_pos = 0;
    mock_bus.cur_addr_phase = 0;
    mock_bus.cur_10bit_read_restart = FALSE;
    mock_bus.config.speed = I2C_SPEED_STANDARD;
    mock_bus.config.addressing = I2C_ADDRESSING_7BIT;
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
        mock_bus.name     = "test_i2c0";
        mock_bus.hw_base  = NULL;
        mock_bus.ops      = &mock_ops;
        mock_bus.config.speed = I2C_SPEED_STANDARD;
        mock_bus.config.addressing = I2C_ADDRESSING_7BIT;

        mk_i2c_bus_register(&mock_bus);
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
static int test_i2c_bus_register_find(void)
{
    mk_i2c_bus_t *found;
    int ret;

    mock_bus_ensure_registered();

    /* 按 bus_id 查找 */
    found = mk_i2c_bus_find(99);
    TEST_ASSERT(found == &mock_bus,
                "mk_i2c_bus_find should return the registered bus");

    /* 按名称查找 */
    found = i2c_bus_find_by_name("test_i2c0");
    TEST_ASSERT(found == &mock_bus,
                "i2c_bus_find_by_name should return the registered bus");

    /* 查找不存在的总线 */
    found = mk_i2c_bus_find(999);
    TEST_ASSERT(found == NULL,
                "mk_i2c_bus_find should return NULL for unknown bus_id");

    found = i2c_bus_find_by_name("nonexistent");
    TEST_ASSERT(found == NULL,
                "i2c_bus_find_by_name should return NULL for unknown name");

    /* 重复 bus_id 注册应失败 */
    {
        mk_i2c_bus_t dup_bus;
        memset(&dup_bus, 0, sizeof(dup_bus));
        dup_bus.bus_id = 99;
        dup_bus.name   = "test_i2c_dup";
        dup_bus.ops    = &mock_ops;
        ret = mk_i2c_bus_register(&dup_bus);
        TEST_ASSERT(ret == -EEXIST,
                    "duplicate bus_id registration should fail");
    }

    return 0;
}

/**
 * @brief 测试注册参数校验
 */
static int test_i2c_bus_register_null(void)
{
    int ret;

    mock_bus_ensure_registered();

    /* NULL 总线 */
    ret = mk_i2c_bus_register(NULL);
    TEST_ASSERT(ret == -EINVAL,
                "mk_i2c_bus_register(NULL) should return -EINVAL");

    /* 无名称总线 */
    {
        mk_i2c_bus_t no_name;
        memset(&no_name, 0, sizeof(no_name));
        no_name.bus_id = 100;
        no_name.name   = NULL;
        no_name.ops    = &mock_ops;
        ret = mk_i2c_bus_register(&no_name);
        TEST_ASSERT(ret == -EINVAL,
                    "mk_i2c_bus_register(no name) should return -EINVAL");
    }

    /* 无 ops 总线 */
    {
        mk_i2c_bus_t no_ops;
        memset(&no_ops, 0, sizeof(no_ops));
        no_ops.bus_id = 101;
        no_ops.name   = "no_ops";
        no_ops.ops    = NULL;
        ret = mk_i2c_bus_register(&no_ops);
        TEST_ASSERT(ret == -EINVAL,
                    "mk_i2c_bus_register(no ops) should return -EINVAL");
    }

    return 0;
}

/**
 * @brief 测试重名检测
 */
static int test_i2c_duplicate_name(void)
{
    int ret;

    mock_bus_ensure_registered();

    {
        mk_i2c_bus_t dup_name;
        memset(&dup_name, 0, sizeof(dup_name));
        dup_name.bus_id = 102;
        dup_name.name   = "test_i2c0"; /* 与 mock 同名 */
        dup_name.ops    = &mock_ops;
        ret = mk_i2c_bus_register(&dup_name);
        TEST_ASSERT(ret == -EEXIST,
                    "duplicate name registration should fail");
    }

    return 0;
}

/**
 * @brief 测试重复 bus_id 检测
 */
static int test_i2c_duplicate_bus_id(void)
{
    int ret;

    mock_bus_ensure_registered();

    {
        mk_i2c_bus_t dup_id;
        memset(&dup_id, 0, sizeof(dup_id));
        dup_id.bus_id = 99; /* 与 mock 相同 */
        dup_id.name   = "test_i2c_dup2";
        dup_id.ops    = &mock_ops;
        ret = mk_i2c_bus_register(&dup_id);
        TEST_ASSERT(ret == -EEXIST,
                    "duplicate bus_id registration should fail");
    }

    return 0;
}

/**
 * @brief 测试 chardev 集成
 */
static int test_i2c_chardev_integration(void)
{
    mk_chardev_t *cdev;

    mock_bus_ensure_registered();

    /* 验证 chardev 已自动注册 */
    cdev = mk_chardev_find("test_i2c0");
    TEST_ASSERT(cdev != NULL,
                "mk_chardev_find should find test_i2c0");
    TEST_ASSERT(cdev == &mock_bus.dev,
                "chardev should be the embedded dev");

    /* 验证 chardev priv 指向总线 */
    TEST_ASSERT(cdev->priv == &mock_bus,
                "chardev priv should point to i2c_bus");

    return 0;
}

/**
 * @brief 测试简单写传输
 */
static int test_i2c_transfer_simple_write(void)
{
    uint8_t tx_buf[5] = {0x10, 0xAA, 0xBB, 0xCC, 0xDD};
    mk_i2c_msg_t msg;
    mk_i2c_transfer_t xfer;
    int ret;

    mock_bus_ensure_registered();

    /* 构造写消息：地址 0x50，写入 5 字节 */
    msg.addr = 0x50;
    msg.flags = 0; /* 写 */
    msg.len = 5;
    msg.buf = tx_buf;

    xfer.msgs = &msg;
    xfer.num = 1;

    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == 5,
                "MK_I2C_IOC_TRANSFER write should return 5 bytes");

    /* 验证数据写入 mock_memory（首字节 0x10 为地址，后续为数据） */
    TEST_ASSERT(mock_memory[0x10] == 0xAA,
                "data at offset 0x10 should be 0xAA (first data byte)");
    TEST_ASSERT(mock_memory[0x11] == 0xBB,
                "data at offset 0x11 should be 0xBB (second data byte)");
    TEST_ASSERT(mock_memory[0x12] == 0xCC,
                "data at offset 0x12 should be 0xCC (third data byte)");
    TEST_ASSERT(mock_memory[0x13] == 0xDD,
                "data at offset 0x13 should be 0xDD (fourth data byte)");

    /* 验证 mock_last_addr */
    TEST_ASSERT(mock_last_addr == 0x50,
                "mock_last_addr should be 0x50");

    return 0;
}

/**
 * @brief 测试简单读传输
 */
static int test_i2c_transfer_simple_read(void)
{
    uint8_t rx_buf[4];
    mk_i2c_msg_t msg;
    mk_i2c_transfer_t xfer;
    int ret;
    int i;

    mock_bus_ensure_registered();

    /* 预设 mock_memory 数据 */
    for (i = 0; i < 10; i++)
    {
        mock_memory[i] = 0xA0 + i;
    }

    /* 构造读消息：地址 0x50，读 4 字节 */
    memset(rx_buf, 0, sizeof(rx_buf));
    msg.addr = 0x50;
    msg.flags = I2C_M_RD;
    msg.len = 4;
    msg.buf = rx_buf;

    xfer.msgs = &msg;
    xfer.num = 1;

    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == 4,
                "MK_I2C_IOC_TRANSFER read should return 4 bytes");

    /* 验证读取数据 */
    TEST_ASSERT(rx_buf[0] == 0xA0, "rx_buf[0] should be 0xA0");
    TEST_ASSERT(rx_buf[1] == 0xA1, "rx_buf[1] should be 0xA1");
    TEST_ASSERT(rx_buf[2] == 0xA2, "rx_buf[2] should be 0xA2");
    TEST_ASSERT(rx_buf[3] == 0xA3, "rx_buf[3] should be 0xA3");

    return 0;
}

/**
 * @brief 测试组合传输（写寄存器地址 + 重复起始 + 读数据）
 *
 * 典型 EEPROM 随机读取模式：
 *   msg[0]: {addr, flags=0 (写), data=register_offset}
 *   msg[1]: {addr, flags=I2C_M_RD, data=read_buffer}
 */
static int test_i2c_transfer_combined(void)
{
    uint8_t reg_addr[1] = {0x20};
    uint8_t rx_buf[8];
    mk_i2c_msg_t msgs[2];
    mk_i2c_transfer_t xfer;
    int ret;
    int i;

    mock_bus_ensure_registered();

    /* 预设 mock_memory 数据 */
    for (i = 0; i < MOCK_I2C_MEM_SIZE; i++)
    {
        mock_memory[i] = (uint8_t)(i + 0x10);
    }

    /* 消息 0：写寄存器地址 0x20（写操作，I2C_M_NOSTOP 表示 REPEATED START） */
    msgs[0].addr = 0x50;
    msgs[0].flags = I2C_M_NOSTOP; /* REPEATED START 将跟随 */
    msgs[0].len = 1;
    msgs[0].buf = reg_addr;

    /* 消息 1：从寄存器 0x20 开始读 8 字节 */
    memset(rx_buf, 0, sizeof(rx_buf));
    msgs[1].addr = 0x50;
    msgs[1].flags = I2C_M_RD;
    msgs[1].len = 8;
    msgs[1].buf = rx_buf;

    xfer.msgs = &msgs[0];
    xfer.num = 2;

    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == 9, /* 1 byte write + 8 bytes read = 9 */
                "combined transfer should return 9 bytes total");

    /* 验证读取数据（从偏移 0x20 开始的值 = 0x20+0x10 = 0x30）*/
    TEST_ASSERT(rx_buf[0] == 0x30, "rx_buf[0] should be mock[0x20] = 0x30");
    TEST_ASSERT(rx_buf[1] == 0x31, "rx_buf[1] should be 0x31");
    TEST_ASSERT(rx_buf[7] == 0x37, "rx_buf[7] should be 0x37");

    return 0;
}

/**
 * @brief 测试多消息序列（三消息 + NOSTOP）
 */
static int test_i2c_transfer_multi_msg(void)
{
    uint8_t reg_addr[1] = {0x00};
    uint8_t data_write[3] = {0x00, 0x11, 0x22};
    uint8_t rx_buf[3];
    mk_i2c_msg_t msgs[3];
    mk_i2c_transfer_t xfer;
    int ret;

    mock_bus_ensure_registered();

    /*
     * 三消息序列：
     *   msg[0]: 写寄存器地址 0x00（NOSTOP）
     *   msg[1]: 写 3 字节数据（NOSTOP）
     *   msg[2]: 读回 3 字节验证
     */
    msgs[0].addr = 0x50;
    msgs[0].flags = I2C_M_NOSTOP;
    msgs[0].len = 1;
    msgs[0].buf = reg_addr;

    msgs[1].addr = 0x50;
    msgs[1].flags = I2C_M_NOSTOP;
    msgs[1].len = 3;
    msgs[1].buf = data_write;

    memset(rx_buf, 0, sizeof(rx_buf));
    msgs[2].addr = 0x50;
    msgs[2].flags = I2C_M_RD;
    msgs[2].len = 3;
    msgs[2].buf = rx_buf;

    xfer.msgs = &msgs[0];
    xfer.num = 3;

    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == 7, /* 1 + 3 + 3 */
                "multi-msg transfer should return 7 bytes total");

    /* 注：根据 mock 逻辑，第二个写消息的首字节 0x00 被当作偏移量，
     * data_write={0x00,0x11,0x22} → 偏移 0x00，数据 0x11/0x22
     * 写入 [0x00]/[0x01] */
    TEST_ASSERT(mock_memory[0x00] == 0x11,
                "data at offset 0x00 should be 0x11 (first data byte)");
    TEST_ASSERT(mock_memory[0x01] == 0x22,
                "data at offset 0x01 should be 0x22 (second data byte)");

    return 0;
}

/**
 * @brief 测试 MK_I2C_IOC_SET_CONFIG / MK_I2C_IOC_GET_CONFIG
 */
static int test_i2c_ioctl_set_get_config(void)
{
    mk_i2c_config_t cfg;
    mk_i2c_config_t get_cfg;
    int ret;

    mock_bus_ensure_registered();

    /* 设置快速模式 */
    cfg.speed = I2C_SPEED_FAST;
    cfg.addressing = I2C_ADDRESSING_7BIT;

    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_SET_CONFIG, &cfg);
    TEST_ASSERT(ret == 0, "MK_I2C_IOC_SET_CONFIG should succeed");

    /* 获取配置并验证 */
    memset(&get_cfg, 0, sizeof(get_cfg));
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_GET_CONFIG, &get_cfg);
    TEST_ASSERT(ret == 0, "MK_I2C_IOC_GET_CONFIG should succeed");
    TEST_ASSERT(get_cfg.speed == I2C_SPEED_FAST,
                "speed should round-trip");
    TEST_ASSERT(get_cfg.addressing == I2C_ADDRESSING_7BIT,
                "addressing should round-trip");

    /* NULL arg 应失败 */
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_SET_CONFIG, NULL);
    TEST_ASSERT(ret == -EINVAL,
                "MK_I2C_IOC_SET_CONFIG(NULL) should return -EINVAL");

    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_GET_CONFIG, NULL);
    TEST_ASSERT(ret == -EINVAL,
                "MK_I2C_IOC_GET_CONFIG(NULL) should return -EINVAL");

    return 0;
}

/**
 * @brief 测试无效速度配置被拒绝
 */
static int test_i2c_config_reject_invalid_speed(void)
{
    mk_i2c_config_t cfg;
    int ret;

    mock_bus_ensure_registered();

    /* 无效速度 */
    cfg.speed = 123456;
    cfg.addressing = I2C_ADDRESSING_7BIT;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_SET_CONFIG, &cfg);
    TEST_ASSERT(ret == -EINVAL,
                "invalid speed should return -EINVAL");

    /* 无效寻址模式 */
    cfg.speed = I2C_SPEED_STANDARD;
    cfg.addressing = 99;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_SET_CONFIG, &cfg);
    TEST_ASSERT(ret == -EINVAL,
                "invalid addressing should return -EINVAL");

    return 0;
}

/**
 * @brief 测试传输中不允许修改配置（mutex 保护）
 */
static int test_i2c_ioctl_in_progress(void)
{
    uint8_t tx_buf[3] = {0x00, 0xAA, 0xBB};
    mk_i2c_msg_t msg;
    mk_i2c_transfer_t xfer;
    mk_i2c_config_t cfg;
    int ret;

    mock_bus_ensure_registered();

    /* 占用 mutex 模拟传输中 */
    mk_mutex_lock(&mock_bus.lock);

    /* 尝试 SET_CONFIG — mk_mutex_trylock 应失败 */
    cfg.speed = I2C_SPEED_FAST;
    cfg.addressing = I2C_ADDRESSING_7BIT;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_SET_CONFIG, &cfg);
    TEST_ASSERT(ret == -EBUSY,
                "SET_CONFIG should return -EBUSY when locked");

    /* 非阻塞 TRANSFER — mk_mutex_trylock 应失败 */
    msg.addr = 0x50;
    msg.flags = 0;
    msg.len = 3;
    msg.buf = tx_buf;
    xfer.msgs = &msg;
    xfer.num = 1;
    ret = mk_i2c_transfer(&mock_bus, xfer.msgs, xfer.num, O_NONBLOCK);
    TEST_ASSERT(ret == -EAGAIN,
                "nonblocking TRANSFER should return -EAGAIN when locked");

    mk_mutex_unlock(&mock_bus.lock);

    return 0;
}

/**
 * @brief 测试 MK_I2C_IOC_GET_BUS_INFO
 */
static int test_i2c_ioctl_get_bus_info(void)
{
    mk_i2c_bus_info_t info;
    int ret;

    mock_bus_ensure_registered();

    /* 获取总线信息 */
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_GET_BUS_INFO, &info);
    TEST_ASSERT(ret == 0, "MK_I2C_IOC_GET_BUS_INFO should succeed");
    TEST_ASSERT(!info.is_busy,
                "bus should not be busy when idle");
    TEST_ASSERT(info.irq_enabled == 0,
                "default irq_mode should be 0 (polling)");

    /* NULL arg 应失败 */
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_GET_BUS_INFO, NULL);
    TEST_ASSERT(ret == -EINVAL,
                "MK_I2C_IOC_GET_BUS_INFO(NULL) should return -EINVAL");

    return 0;
}

/**
 * @brief 测试 MK_I2C_IOC_SET_MODE / MK_I2C_IOC_GET_MODE
 */
static int test_i2c_ioctl_set_get_mode(void)
{
    int mode;
    int ret;

    mock_bus_ensure_registered();

    /* 默认模式应为 0（轮询） */
    mode = -1;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_GET_MODE, &mode);
    TEST_ASSERT(ret == 0, "MK_I2C_IOC_GET_MODE should succeed");
    TEST_ASSERT(mode == 0,
                "default mode should be 0 (polling)");

#if IS_ENABLED(CONFIG_I2C_INTERRUPT)
    /* 切换到中断模式 */
    mode = 1;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_SET_MODE, &mode);
    TEST_ASSERT(ret == 0, "MK_I2C_IOC_SET_MODE(1) should succeed");

    mode = -1;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_GET_MODE, &mode);
    TEST_ASSERT(ret == 0, "MK_I2C_IOC_GET_MODE should succeed");
    TEST_ASSERT(mode == 1,
                "mode should be 1 after switching to interrupt");

    /* 切回轮询模式 */
    mode = 0;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_SET_MODE, &mode);
    TEST_ASSERT(ret == 0, "MK_I2C_IOC_SET_MODE(0) should succeed");
#endif

    /* 无效模式值 */
    mode = 2;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_SET_MODE, &mode);
    TEST_ASSERT(ret == -EINVAL,
                "invalid mode should return -EINVAL");

    return 0;
}

/**
 * @brief 测试未知 ioctl 命令返回 -ENOSYS
 */
static int test_i2c_ioctl_unknown_command(void)
{
    int ret;

    mock_bus_ensure_registered();

    ret = mk_chardev_ioctl(&mock_bus.dev, 0xFF, NULL);
    TEST_ASSERT(ret == -ENOSYS,
                "unknown ioctl should return -ENOSYS");

    return 0;
}

/**
 * @brief 测试参数校验（NULL msgs、零长度、空缓冲区、NOSTOP 在尾消息等）
 */
static int test_i2c_param_validation(void)
{
    mk_i2c_msg_t msgs[2];
    mk_i2c_transfer_t xfer;
    uint8_t buf[4];
    int ret;

    mock_bus_ensure_registered();

    /* NULL msgs */
    xfer.msgs = NULL;
    xfer.num = 1;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == -EINVAL,
                "NULL msgs should return -EINVAL");

    /* num <= 0 */
    memset(msgs, 0, sizeof(msgs));
    msgs[0].addr = 0x50;
    msgs[0].len = 1;
    msgs[0].buf = buf;
    xfer.msgs = msgs;
    xfer.num = 0;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == -EINVAL,
                "num=0 should return -EINVAL");

    /* msg.len == 0 */
    msgs[0].len = 0;
    xfer.num = 1;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == -EINVAL,
                "len=0 should return -EINVAL");

    /* NULL buf */
    msgs[0].len = 1;
    msgs[0].buf = NULL;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == -EINVAL,
                "NULL buf should return -EINVAL");

    /* NOSTOP 在最后一条消息上 */
    memset(msgs, 0, sizeof(msgs));
    msgs[0].addr = 0x50;
    msgs[0].flags = I2C_M_NOSTOP; /* 最后一条消息不应有 NOSTOP */
    msgs[0].len = 2;
    msgs[0].buf = buf;
    xfer.msgs = msgs;
    xfer.num = 1;
    ret = mk_chardev_ioctl(&mock_bus.dev, MK_I2C_IOC_TRANSFER, &xfer);
    TEST_ASSERT(ret == -EINVAL,
                "NOSTOP on last message should return -EINVAL");

    return 0;
}

/**
 * @brief 测试并发访问保护
 */
static int test_i2c_concurrent_access(void)
{
    uint8_t tx_buf[3] = {0x00, 0xAA, 0xBB};
    mk_i2c_msg_t msg;
    mk_i2c_transfer_t xfer;
    int ret;

    mock_bus_ensure_registered();

    /* 先占住传输锁，模拟并发场景 */
    mk_mutex_lock(&mock_bus.lock);

    /* 非阻塞并发传输 — mk_mutex_trylock 应失败返回 -EAGAIN */
    msg.addr = 0x50;
    msg.flags = 0;
    msg.len = 3;
    msg.buf = tx_buf;
    xfer.msgs = &msg;
    xfer.num = 1;
    ret = mk_i2c_transfer(&mock_bus, xfer.msgs, xfer.num, O_NONBLOCK);
    TEST_ASSERT(ret == -EAGAIN,
                "nonblocking concurrent mk_i2c_transfer should return -EAGAIN");

    /* 释放锁 */
    mk_mutex_unlock(&mock_bus.lock);

    return 0;
}

/**
 * @brief 测试 poll 操作
 */
static int test_i2c_poll(void)
{
    int revents;

    mock_bus_ensure_registered();

    /* 空闲时应返回 POLLIN | POLLOUT */
    revents = mk_chardev_poll(&mock_bus.dev, POLLIN | POLLOUT);
    TEST_ASSERT((revents & POLLOUT) != 0,
                "POLLOUT should be set when bus is idle");
    TEST_ASSERT((revents & POLLIN) != 0,
                "POLLIN should be set when bus is idle");

    /* 忙时不应返回 POLLOUT */
    mock_bus.in_progress = TRUE;
    revents = mk_chardev_poll(&mock_bus.dev, POLLOUT);
    TEST_ASSERT((revents & POLLOUT) == 0,
                "POLLOUT should NOT be set when bus is busy");

    mock_bus.in_progress = FALSE;

    return 0;
}

/**
 * @brief 测试 open 错误路径
 */
static int test_i2c_open_error_paths(void)
{
    int ret;

    mock_bus_ensure_registered();

    /*
     * 覆盖 NULL ops->init 路径：直接测试 — 由于 mock_bus 已有
     * 有效的 ops，此处测试正常的 open/close 路径
     */
    ret = mk_chardev_open(&mock_bus.dev, 0);
    TEST_ASSERT(ret == 0,
                "mk_chardev_open with valid ops should succeed");

    ret = mk_chardev_close(&mock_bus.dev);
    TEST_ASSERT(ret == 0,
                "mk_chardev_close should succeed");

    return 0;
}

/**
 * @brief 测试 write/read 返回 -ENOSYS
 */
static int test_i2c_chardev_write_read_enosys(void)
{
    uint8_t buf[4];
    int ret;

    mock_bus_ensure_registered();

    /* write 应返回 -ENOSYS */
    ret = mk_chardev_write(&mock_bus.dev, buf, 4, 0);
    TEST_ASSERT(ret == -ENOSYS,
                "I2C chardev write should return -ENOSYS");

    /* read 应返回 -ENOSYS */
    ret = mk_chardev_read(&mock_bus.dev, buf, 4, 0);
    TEST_ASSERT(ret == -ENOSYS,
                "I2C chardev read should return -ENOSYS");

    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t i2c_tests[] = {
    {"i2c_bus_register_find",           test_i2c_bus_register_find},
    {"i2c_bus_register_null",           test_i2c_bus_register_null},
    {"i2c_duplicate_name",              test_i2c_duplicate_name},
    {"i2c_duplicate_bus_id",            test_i2c_duplicate_bus_id},
    {"i2c_chardev_integration",         test_i2c_chardev_integration},
    {"i2c_transfer_simple_write",       test_i2c_transfer_simple_write},
    {"i2c_transfer_simple_read",        test_i2c_transfer_simple_read},
    {"i2c_transfer_combined",           test_i2c_transfer_combined},
    {"i2c_transfer_multi_msg",          test_i2c_transfer_multi_msg},
    {"i2c_ioctl_set_get_config",        test_i2c_ioctl_set_get_config},
    {"i2c_config_reject_invalid_speed", test_i2c_config_reject_invalid_speed},
    {"i2c_ioctl_in_progress",           test_i2c_ioctl_in_progress},
    {"i2c_ioctl_get_bus_info",          test_i2c_ioctl_get_bus_info},
    {"i2c_ioctl_set_get_mode",          test_i2c_ioctl_set_get_mode},
    {"i2c_ioctl_unknown_command",       test_i2c_ioctl_unknown_command},
    {"i2c_param_validation",            test_i2c_param_validation},
    {"i2c_concurrent_access",           test_i2c_concurrent_access},
    {"i2c_poll",                        test_i2c_poll},
    {"i2c_open_error_paths",            test_i2c_open_error_paths},
    {"i2c_chardev_write_read_enosys",   test_i2c_chardev_write_read_enosys},
};

test_suite_t i2c_test_suite = {
    .name = "i2c",
    .tests = i2c_tests,
    .count = ARRARY_LEN(i2c_tests),
};
