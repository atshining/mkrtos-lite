/**
 * @file w25qxx.c
 * @author ATShining (1358745329@qq.com)
 * @brief W25Qxx SPI NOR Flash 块设备驱动 (SPI2)
 * @version 0.2
 * @date 2026-06-24
 *
 * @copyright Copyright (c) 2026
 *
 * 将 Winbond W25Qxx 系列 SPI NOR Flash 暴露为 blkdev 设备，
 * 供 LittleFS 等文件系统使用。
 *
 * 硬件连接（SPI2 / spi1）：
 *   SCK  → SPI2 SCK  (PB13)
 *   MOSI → SPI2 MOSI (PB15)
 *   MISO → SPI2 MISO (PB14)
 *   CS#  → SPI2 NSS  (PB12) — 默认硬件 NSS + SPE 开关控制；
 *           当设备树有 cs-gpios 属性时使用 GPIO 手动控制
 *
 * 设备规格（JEDEC ID 自动检测）：
 *   block_size   = 4096 (4KB, 与 Sector Erase 一致)
 *   page_size    = 256  (页编程单位)
 *   容量通过 JEDEC ID 自动检测，支持 W25Q16~W25Q256
 *
 * 使用方式：
 *   1. 使能 Kconfig: CONFIG_DRV_W25QXX=y, CONFIG_DRV_SPI_STM32_SPI2=y
 *   2. 设备自动注册为 /dev/flash-spi1
 *   3. 挂载: mk_vfs_mount_ext("/data", "littlefs", "flash-spi1", 0);
 */

#include <util.h>
#if IS_ENABLED(CONFIG_DRV_W25QXX)

#include <blkdev.h>
#include <spi_core.h>
#include <auto_call.h>
#include <err.h>
#include <string.h>
#include <printk.h>

#include <stm32f2xx_spi.h>

/* HardTree */
#define MK_HT_COMPAT  winbond_w25qxx
#include "htree/mk_hardtree.h"
#include "htree/mk_hardtree_driver.h"
#define W25QXX_NODE  MK_HT_INST(winbond_w25qxx, 0)

#if MK_HT_NODE_HAS_PROP(W25QXX_NODE, cs_gpios)
#include <gpio_core.h>
#include <stm32f2xx_gpio.h>
#endif

/* ================================================================
 * W25Qxx 指令集
 * ================================================================ */

#define W25Q_CMD_WRITE_ENABLE       0x06
#define W25Q_CMD_WRITE_DISABLE      0x04
#define W25Q_CMD_READ_STATUS1       0x05
#define W25Q_CMD_READ_STATUS2       0x35
#define W25Q_CMD_READ_STATUS3       0x15
#define W25Q_CMD_READ_DATA          0x03
#define W25Q_CMD_PAGE_PROGRAM       0x02
#define W25Q_CMD_SECTOR_ERASE       0x20  /* 4KB */
#define W25Q_CMD_BLOCK_ERASE_32K    0x52
#define W25Q_CMD_BLOCK_ERASE_64K    0xD8
#define W25Q_CMD_CHIP_ERASE         0xC7  /* 注意：耗时数十秒 */
#define W25Q_CMD_READ_JEDEC_ID      0x9F

/* 状态寄存器位 */
#define W25Q_SR1_BUSY               0x01  /* WIP: Write In Progress */
#define W25Q_SR1_WEL                0x02  /* Write Enable Latch */
#define W25Q_SR1_BP0                0x04  /* Block Protect 0 */
#define W25Q_SR1_BP1                0x08  /* Block Protect 1 */
#define W25Q_SR1_BP2                0x10  /* Block Protect 2 */
#define W25Q_SR1_BP_MASK            0x1C  /* BP2:BP0 */
#define W25Q_SR2_CMP                0x40  /* Complement Protect */

/* ================================================================
 * 设备几何参数
 * ================================================================ */

#define W25Q_PAGE_SIZE              256
#define W25Q_BLOCK_SIZE             4096

/* SPI 总线配置 */
#define W25Q_SPI_BUS_NAME           MK_HT_NODE_PROP(W25QXX_NODE, bus)

/* ================================================================
 * 自定义 IOCTL 命令
 * ================================================================ */

/** @brief 32KB 块擦除，arg 为 uint32_t 逻辑块号（必须 32KB 对齐） */
#define W25QXX_IOC_BLOCK_ERASE_32K  0x10

/** @brief 64KB 块擦除，arg 为 uint32_t 逻辑块号（必须 64KB 对齐） */
#define W25QXX_IOC_BLOCK_ERASE_64K  0x11

/** @brief 全片擦除（耗时数十秒，无参数） */
#define W25QXX_IOC_CHIP_ERASE       0x12

/* ================================================================
 * JEDEC ID 自动容量检测
 * ================================================================ */

/**
 * @brief JEDEC ID → 容量映射表条目
 */
typedef struct w25qxx_jedec_entry {
    uint16_t device_id;       /* JEDEC Device ID (高8位 | 低8位) */
    uint32_t capacity_bytes;  /* 容量（字节） */
    const char *model;        /* 型号名 */
} w25qxx_jedec_entry_t;

static const w25qxx_jedec_entry_t w25qxx_jedec_table[] = {
    { 0x4015,   2 * 1024 * 1024, "W25Q16"  },
    { 0x4016,   4 * 1024 * 1024, "W25Q32"  },
    { 0x4017,   8 * 1024 * 1024, "W25Q64"  },
    { 0x4018,  16 * 1024 * 1024, "W25Q128" },
    { 0x4019,  32 * 1024 * 1024, "W25Q256" },
    { 0, 0, NULL },  /* 哨兵 */
};

/**
 * @brief 根据 JEDEC Device ID 查找容量
 */
static int w25qxx_lookup_capacity(uint16_t device_id, uint32_t *capacity,
                                   const char **model)
{
    const w25qxx_jedec_entry_t *entry = w25qxx_jedec_table;

    while (entry->model != NULL)
    {
        if (entry->device_id == device_id)
        {
            *capacity = entry->capacity_bytes;
            *model    = entry->model;
            return 0;
        }
        entry++;
    }

    return -ENODEV;
}

/* ================================================================
 * 驱动私有数据
 * ================================================================ */

typedef struct w25qxx_dev_priv {
    mk_spi_bus_t   *spi;           /* SPI 总线指针 */
    uint32_t     capacity;      /* 检测到的容量（字节） */
#if MK_HT_NODE_HAS_PROP(W25QXX_NODE, cs_gpios)
    mk_gpio_chip_t *cs_gpio;       /* CS GPIO 芯片 */
    uint8_t      cs_pin;        /* CS GPIO 引脚号 */
#endif
} w25qxx_dev_priv_t;

static w25qxx_dev_priv_t w25qxx_priv;

/* ================================================================
 * CS 片选控制
 *
 * 两种模式：
 *   1. GPIO CS (设备树 cs-gpios 存在时)：通过 GPIO 引脚手动控制，
 *      适用于真实硬件多设备 SPI 总线。
 *   2. SSI 位控制 (默认)：在 SPI_NSS_Soft 模式 (SSM=1) 下，
 *      通过操作 SPI_CR1 的 SSI 位控制 NSS 信号。
 *      QEMU 的 stm32f2xx_spi 模型通过 update_cs() 自动将 SSI
 *      反映到 Flash 的 ssi-gpio-cs 线。
 * ================================================================ */

#if MK_HT_NODE_HAS_PROP(W25QXX_NODE, cs_gpios)

/**
 * @brief 拉低 CS（选中芯片）— GPIO 模式
 */
static inline int w25qxx_cs_assert(void)
{
    return w25qxx_priv.cs_gpio->ops->write_pin(
        w25qxx_priv.cs_gpio, w25qxx_priv.cs_pin, 0);
}

/**
 * @brief 拉高 CS（取消选中）— GPIO 模式
 */
static inline int w25qxx_cs_deassert(void)
{
    return w25qxx_priv.cs_gpio->ops->write_pin(
        w25qxx_priv.cs_gpio, w25qxx_priv.cs_pin, 1);
}

#else  /* SSI 位控制 (no cs-gpios in DT) */

/**
 * @brief 拉低 CS（选中芯片）— 置位 SSI，QEMU update_cs() 驱动 flash CS 为低
 */
static inline int w25qxx_cs_assert(void)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)w25qxx_priv.spi->hw_base;
    spi->CR1 |= (1 << 8);  /* SSI=1 → NSS 有效 */
    return 0;
}

/**
 * @brief 拉高 CS（取消选中）— 清零 SSI，QEMU update_cs() 驱动 flash CS 为高
 */
static inline int w25qxx_cs_deassert(void)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)w25qxx_priv.spi->hw_base;

    /* 等待当前字节传输完成 */
    while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_BSY) == SET)
        ;

    spi->CR1 &= ~(1 << 8);  /* SSI=0 → NSS 无效，命令锁存 */
    return 0;
}

#endif /* cs-gpios */

/* ================================================================
 * SPI 底层通信辅助函数
 * ================================================================ */

/**
 * @brief 执行 SPI 写入（命令 + 可选地址 + 可选数据）
 *
 * 在单次 mk_spi_transfer 中发送命令、3 字节地址（大端）和数据。
 * 全程保持 CS 有效。
 *
 * @param cmd      命令字节
 * @param addr     24 位地址（仅低 24 位有效，<0 表示无地址阶段）
 * @param tx       待发送数据（可为 NULL）
 * @param tx_len   数据长度
 * @return 0 成功，负值失败
 */
static int w25qxx_spi_write(uint8_t cmd, int32_t addr,
                             const uint8_t *tx, size_t tx_len)
{
    uint8_t buf[4 + W25Q_PAGE_SIZE]; /* cmd + addr(3) + data */
    size_t  total = 0;
    int     ret;

    buf[total++] = cmd;

    if (addr >= 0)
    {
        buf[total++] = (uint8_t)((addr >> 16) & 0xFF);
        buf[total++] = (uint8_t)((addr >> 8)  & 0xFF);
        buf[total++] = (uint8_t)( addr        & 0xFF);
    }

    if (tx && tx_len > 0)
    {
        memcpy(&buf[total], tx, tx_len);
        total += tx_len;
    }

    ret = w25qxx_cs_assert();
    if (ret < 0) return ret;

    ret = mk_spi_transfer(w25qxx_priv.spi, buf, NULL, total, 0);

    w25qxx_cs_deassert();
    return (ret > 0) ? 0 : ret;
}

/**
 * @brief 执行 SPI 读取（命令 + 地址 + 读数据）
 *
 * 分两次传输（命令+地址 → 读数据），CS 全程保持有效。
 *
 * @param cmd    命令字节
 * @param addr   24 位地址
 * @param rx     接收缓冲区
 * @param rx_len 读取长度
 * @return 0 成功，负值失败
 */
static int w25qxx_spi_read(uint8_t cmd, uint32_t addr,
                            uint8_t *rx, size_t rx_len)
{
    int     ret;
    uint8_t cmd_buf[4];

    if (!rx || rx_len == 0)
        return 0;

    cmd_buf[0] = cmd;
    cmd_buf[1] = (uint8_t)((addr >> 16) & 0xFF);
    cmd_buf[2] = (uint8_t)((addr >> 8)  & 0xFF);
    cmd_buf[3] = (uint8_t)( addr        & 0xFF);

    ret = w25qxx_cs_assert();
    if (ret < 0) return ret;

    /* 阶段1：发送命令 + 3 字节地址 */
    ret = mk_spi_transfer(w25qxx_priv.spi, cmd_buf, NULL, 4, 0);
    if (ret < 0) goto out;

    /* 阶段2：发送 dummy 字节，读取数据 */
    ret = mk_spi_transfer(w25qxx_priv.spi, NULL, rx, rx_len, 0);

out:
    w25qxx_cs_deassert();
    return (ret > 0) ? 0 : ret;
}

/**
 * @brief 读取状态寄存器（CS 全程保持有效）
 *
 * @param cmd  状态寄存器命令（0x05=SR1, 0x35=SR2, 0x15=SR3）
 * @param val  输出寄存器值
 * @return 0 成功，负值失败
 */
static int w25qxx_read_status(uint8_t cmd, uint8_t *val)
{
    int ret;

    ret = w25qxx_cs_assert();
    if (ret < 0) return ret;

    /* 发送命令字节 */
    ret = mk_spi_transfer(w25qxx_priv.spi, &cmd, NULL, 1, 0);
    if (ret < 0) goto out;

    /* 读取状态字节 */
    ret = mk_spi_transfer(w25qxx_priv.spi, NULL, val, 1, 0);

out:
    w25qxx_cs_deassert();
    return (ret > 0) ? 0 : ret;
}

/**
 * @brief 等待 WIP (Write In Progress) 位清除
 *
 * 轮询 SR1 的 BUSY 位直到清除或超时。
 *
 * @return 0 就绪，-ETIMEDOUT 超时，负值通信错误
 */
static int w25qxx_wait_busy(void)
{
    uint8_t sr1;
    int     ret;
    int     timeout = 100000; /* 页编程~3ms, 扇区擦除~400ms, 块擦除~2s, 全片~80s */

    while (timeout-- > 0)
    {
        ret = w25qxx_read_status(W25Q_CMD_READ_STATUS1, &sr1);
        if (ret < 0)
            return ret;

        if (!(sr1 & W25Q_SR1_BUSY))
            return 0;
    }

    return -ETIMEDOUT;
}

/**
 * @brief 诊断并打印写保护状态
 *
 * 读取 SR1/SR2，解析 BP/CMP/SRP 位并打印保护范围。
 * 在 Write Enable 失败时调用，辅助诊断。
 */
static void w25qxx_diagnose_write_protect(void)
{
    uint8_t sr1, sr2;
    int     ret;

    ret = w25qxx_read_status(W25Q_CMD_READ_STATUS1, &sr1);
    if (ret < 0)
    {
        mk_printk("w25qxx: failed to read SR1: %d\n", ret);
        return;
    }

    ret = w25qxx_read_status(W25Q_CMD_READ_STATUS2, &sr2);
    if (ret < 0)
    {
        mk_printk("w25qxx: failed to read SR2: %d\n", ret);
        return;
    }

    uint8_t bp  = (sr1 & W25Q_SR1_BP_MASK) >> 2;
    uint8_t cmp = (sr2 & W25Q_SR2_CMP) ? 1 : 0;

    if (bp == 0 && cmp == 0)
    {
        mk_printk("w25qxx: no block protection active\n");
        return;
    }

    /* 根据 BP 位计算保护比例（CMP=0 时保护顶部，CMP=1 时保护底部） */
    static const uint8_t bp_fraction[] = {
        0,   /* 000: none (handled above) */
        64,  /* 001: 1/64 */
        32,  /* 010: 1/32 */
        16,  /* 011: 1/16 */
        8,   /* 100: 1/8 */
        4,   /* 101: 1/4 */
        2,   /* 110: 1/2 */
        1,   /* 111: all */
    };

    mk_printk("w25qxx: BLOCK PROTECT ACTIVE! SR1=0x%02X SR2=0x%02X "
           "(BP=%u CMP=%u, protected=~%u/%u of flash)\n",
           sr1, sr2, bp, cmp,
           (unsigned int)(cmp ? bp_fraction[bp] - 1 : 1),
           (unsigned int)bp_fraction[bp]);
    mk_printk("w25qxx: use 'write SR1=0x00' to clear protection bits\n");
}

/**
 * @brief 发送 Write Enable 并验证 WEL 置位
 *
 * 若 WEL 未置位，会自动诊断写保护状态。
 *
 * @return 0 成功，负值失败
 */
static int w25qxx_write_enable(void)
{
    int     ret;
    uint8_t sr1;

    ret = w25qxx_spi_write(W25Q_CMD_WRITE_ENABLE, -1, NULL, 0);
    if (ret < 0)
        return ret;

    /* 验证 WEL 位已置位 */
    ret = w25qxx_read_status(W25Q_CMD_READ_STATUS1, &sr1);
    if (ret < 0)
        return ret;

    if (!(sr1 & W25Q_SR1_WEL))
    {
        mk_printk("w25qxx: write enable failed (WEL not set, SR1=0x%02X)\n", sr1);
        /* 未设置 WEL 通常意味着块保护生效 → 诊断 */
        w25qxx_diagnose_write_protect();
        return -EROFS;
    }

    return 0;
}

/* ================================================================
 * blkdev_ops 实现
 * ================================================================ */

/**
 * @brief 块读取
 */
static int w25qxx_read(void *priv, uint32_t block, uint32_t off,
                        void *buf, uint32_t size)
{
    (void)priv;
    uint32_t addr;
    int      ret;

    if (!buf || size == 0)
        return -EINVAL;

    if (off + size > W25Q_BLOCK_SIZE)
        return -EINVAL;

    if (block >= w25qxx_priv.capacity / W25Q_BLOCK_SIZE)
        return -EINVAL;

    addr = block * W25Q_BLOCK_SIZE + off;

    ret = w25qxx_spi_read(W25Q_CMD_READ_DATA, addr, (uint8_t *)buf, size);
    return ret;
}

/**
 * @brief 块写入（页编程，自动跨页分页）
 */
static int w25qxx_write(void *priv, uint32_t block, uint32_t off,
                         const void *buf, uint32_t size)
{
    (void)priv;
    uint32_t      addr;
    const uint8_t *data = (const uint8_t *)buf;
    int            ret;

    if (!buf || size == 0)
        return -EINVAL;

    if (off + size > W25Q_BLOCK_SIZE)
        return -EINVAL;

    if (block >= w25qxx_priv.capacity / W25Q_BLOCK_SIZE)
        return -EINVAL;

    addr = block * W25Q_BLOCK_SIZE + off;

    while (size > 0)
    {
        uint32_t page_offset   = addr & (W25Q_PAGE_SIZE - 1);
        uint32_t space_in_page = W25Q_PAGE_SIZE - page_offset;
        uint32_t chunk         = (size < space_in_page) ? size : space_in_page;

        ret = w25qxx_write_enable();
        if (ret < 0)
            return ret;

        ret = w25qxx_spi_write(W25Q_CMD_PAGE_PROGRAM, (int32_t)addr,
                                data, chunk);
        if (ret < 0)
            return ret;

        ret = w25qxx_wait_busy();
        if (ret < 0)
            return ret;

        addr += chunk;
        data += chunk;
        size -= chunk;
    }

    return 0;
}

/**
 * @brief 扇区擦除（4KB）
 */
static int w25qxx_erase(void *priv, uint32_t block)
{
    (void)priv;
    uint32_t addr;
    int      ret;

    if (block >= w25qxx_priv.capacity / W25Q_BLOCK_SIZE)
        return -EINVAL;

    addr = block * W25Q_BLOCK_SIZE;

    ret = w25qxx_write_enable();
    if (ret < 0)
        return ret;

    ret = w25qxx_spi_write(W25Q_CMD_SECTOR_ERASE, (int32_t)addr, NULL, 0);
    if (ret < 0)
        return ret;

    ret = w25qxx_wait_busy();
    return ret;
}

/**
 * @brief 32KB 块擦除
 *
 * @param block 逻辑块号（必须 8-block = 32KB 对齐）
 */
static int w25qxx_block_erase_32k(uint32_t block)
{
    uint32_t addr;
    int      ret;

    /* 32KB = 8 * 4KB blocks，检查对齐和范围 */
    if ((block & 0x7) || (block >= w25qxx_priv.capacity / W25Q_BLOCK_SIZE))
        return -EINVAL;

    addr = block * W25Q_BLOCK_SIZE;

    ret = w25qxx_write_enable();
    if (ret < 0)
        return ret;

    ret = w25qxx_spi_write(W25Q_CMD_BLOCK_ERASE_32K, (int32_t)addr, NULL, 0);
    if (ret < 0)
        return ret;

    ret = w25qxx_wait_busy();
    return ret;
}

/**
 * @brief 64KB 块擦除
 *
 * @param block 逻辑块号（必须 16-block = 64KB 对齐）
 */
static int w25qxx_block_erase_64k(uint32_t block)
{
    uint32_t addr;
    int      ret;

    /* 64KB = 16 * 4KB blocks，检查对齐和范围 */
    if ((block & 0xF) || (block >= w25qxx_priv.capacity / W25Q_BLOCK_SIZE))
        return -EINVAL;

    addr = block * W25Q_BLOCK_SIZE;

    ret = w25qxx_write_enable();
    if (ret < 0)
        return ret;

    ret = w25qxx_spi_write(W25Q_CMD_BLOCK_ERASE_64K, (int32_t)addr, NULL, 0);
    if (ret < 0)
        return ret;

    ret = w25qxx_wait_busy();
    return ret;
}

/**
 * @brief 全片擦除
 *
 * 警告：耗时数十秒（W25Q128 约 80 秒），期间设备不可用。
 */
static int w25qxx_chip_erase(void)
{
    int ret;

    ret = w25qxx_write_enable();
    if (ret < 0)
        return ret;

    ret = w25qxx_spi_write(W25Q_CMD_CHIP_ERASE, -1, NULL, 0);
    if (ret < 0)
        return ret;

    /* 全片擦除超时需要很长（W25Q128 最大 100 秒） */
    uint8_t sr1;
    int     timeout = 2000000;

    while (timeout-- > 0)
    {
        ret = w25qxx_read_status(W25Q_CMD_READ_STATUS1, &sr1);
        if (ret < 0)
            return ret;

        if (!(sr1 & W25Q_SR1_BUSY))
            return 0;
    }

    return -ETIMEDOUT;
}

/**
 * @brief 同步 — NOR Flash 写入立即生效
 */
static int w25qxx_sync(void *priv)
{
    (void)priv;
    return 0;
}

/**
 * @brief IO 控制
 *
 * 支持 BLKDEV 标准 ioctl 和 W25Qxx 自定义命令。
 */
static int w25qxx_ioctl(void *priv, int cmd, void *arg)
{
    w25qxx_dev_priv_t *wp = (w25qxx_dev_priv_t *)priv;

    switch (cmd)
    {
    case MK_BLKDEV_IOC_GET_GEOM:
        if (!arg)
            return -EINVAL;
        {
            mk_blkdev_geom_t *geom = (mk_blkdev_geom_t *)arg;
            geom->block_size  = W25Q_BLOCK_SIZE;
            geom->block_count = wp->capacity / W25Q_BLOCK_SIZE;
            geom->read_size   = 1;
            geom->write_size  = 1;
        }
        return 0;

    case W25QXX_IOC_BLOCK_ERASE_32K:
        if (!arg)
            return -EINVAL;
        return w25qxx_block_erase_32k(*(const uint32_t *)arg);

    case W25QXX_IOC_BLOCK_ERASE_64K:
        if (!arg)
            return -EINVAL;
        return w25qxx_block_erase_64k(*(const uint32_t *)arg);

    case W25QXX_IOC_CHIP_ERASE:
        return w25qxx_chip_erase();

    default:
        return -ENOSYS;
    }
}

/* ================================================================
 * blkdev_ops 实例
 * ================================================================ */

static const mk_blkdev_ops_t w25qxx_ops = {
    .read  = w25qxx_read,
    .write = w25qxx_write,
    .erase = w25qxx_erase,
    .sync  = w25qxx_sync,
    .ioctl = w25qxx_ioctl,
};

/* ================================================================
 * mk_blkdev_t 设备实例
 * ================================================================ */

static mk_blkdev_t w25qxx_dev = {
    .name        = "flash-spi1",
    .priv        = &w25qxx_priv,
    .ops         = &w25qxx_ops,
    .block_size  = W25Q_BLOCK_SIZE,
    .block_count = 0,   /* 在 init 中通过 JEDEC ID 检测后更新 */
    .read_size   = 1,
    .write_size  = 1,
};

/* ================================================================
 * JEDEC ID 容量检测
 * ================================================================ */

/**
 * @brief 读取 JEDEC ID 并确定 Flash 容量
 */
static int w25qxx_detect_capacity(uint32_t *capacity, const char **model)
{
    int      ret;
    uint8_t  jedec_id[3];
    uint8_t  cmd = W25Q_CMD_READ_JEDEC_ID;

    ret = w25qxx_cs_assert();
    if (ret < 0) return ret;

    /* 发送 JEDEC ID 命令 */
    ret = mk_spi_transfer(w25qxx_priv.spi, &cmd, NULL, 1, 0);
    if (ret < 0) goto out;

    /* 读取 3 字节 ID */
    ret = mk_spi_transfer(w25qxx_priv.spi, NULL, jedec_id, 3, 0);
    if (ret < 0) goto out;

    /* 验证 Manufacturer ID */
    if (jedec_id[0] != 0xEF)
    {
        mk_printk("w25qxx: unknown manufacturer 0x%02X (expected 0xEF)\n",
               jedec_id[0]);
        ret = -ENODEV;
        goto out;
    }

    /* 构造 16 位 Device ID */
    uint16_t device_id = (uint16_t)((jedec_id[1] << 8) | jedec_id[2]);

    ret = w25qxx_lookup_capacity(device_id, capacity, model);
    if (ret < 0)
    {
        mk_printk("w25qxx: unknown device ID 0x%04X\n", device_id);
    }

out:
    w25qxx_cs_deassert();
    return ret;
}

/* ================================================================
 * 初始化 & 去初始化
 * ================================================================ */

/*
 * 根据目标频率选择最合适的 SPI prescaler
 * APB1=30MHz (SPI2/3), APB2=60MHz (SPI1)
 */
static uint16_t w25qxx_prescaler_from_freq(uint32_t freq_hz)
{
    const uint32_t apb_clk = 30000000;
    uint32_t div;
    if (freq_hz == 0) return SPI_BaudRatePrescaler_256;
    div = apb_clk / freq_hz;
    if (div <= 2)   return SPI_BaudRatePrescaler_2;
    if (div <= 4)   return SPI_BaudRatePrescaler_4;
    if (div <= 8)   return SPI_BaudRatePrescaler_8;
    if (div <= 16)  return SPI_BaudRatePrescaler_16;
    if (div <= 32)  return SPI_BaudRatePrescaler_32;
    if (div <= 64)  return SPI_BaudRatePrescaler_64;
    if (div <= 128) return SPI_BaudRatePrescaler_128;
    return SPI_BaudRatePrescaler_256;
}

static void w25qxx_init(void)
{
    int               ret;
    uint32_t          capacity = 0;
    const char       *model    = NULL;

    /* 1. 查找 SPI1 总线 */
    w25qxx_priv.spi = mk_spi_bus_find_by_name(W25Q_SPI_BUS_NAME);
    if (!w25qxx_priv.spi)
    {
        mk_printk("w25qxx: SPI bus \"%s\" not found\n", W25Q_SPI_BUS_NAME);
        return;
    }

    /* 2. 初始化 SPI 硬件 */
    ret = w25qxx_priv.spi->ops->init(w25qxx_priv.spi);
    if (ret < 0)
    {
        mk_printk("w25qxx: SPI init failed: %d\n", ret);
        return;
    }

    /* 3. 配置 SPI 参数（Mode 0, MSB, 高速） */
    mk_spi_config_t spi_cfg = {
        .mode      = SPI_Mode_Master,
        .direction = SPI_Direction_2Lines_FullDuplex,
        .data_size = SPI_DataSize_8b,
        .cpol      = SPI_CPOL_Low,
        .cpha      = SPI_CPHA_1Edge,
        .first_bit = SPI_FirstBit_MSB,
        .prescaler = MK_HT_NODE_HAS_PROP(W25QXX_NODE, spi_max_frequency) \
            ? w25qxx_prescaler_from_freq( \
                (uint32_t)MK_HT_NODE_PROP_ELEM(W25QXX_NODE, spi_max_frequency, 0, 0)) \
            : SPI_BaudRatePrescaler_2,
        .nss       = SPI_NSS_Soft,
        .crc_poly  = 0,
    };
    ret = w25qxx_priv.spi->ops->configure(w25qxx_priv.spi, &spi_cfg);
    if (ret < 0)
    {
        mk_printk("w25qxx: SPI configure failed: %d\n", ret);
        goto err_deinit;
    }

    /*
     * configure 后 SSM=1, SSI=1，即 CS 处于有效态（低电平）。
     * 清零 SSI 使 CS 恢复高电平（空闲态），后续命令通过
     * w25qxx_cs_assert/deassert 操作 SSI 位来控制片选。
     */
    {
        SPI_TypeDef *spi = (SPI_TypeDef *)w25qxx_priv.spi->hw_base;
        spi->CR1 &= ~(1 << 8);  /* SSI=0 → CS 高 */
    }

    /* 4. 可选：GPIO CS 初始化 */
#if MK_HT_NODE_HAS_PROP(W25QXX_NODE, cs_gpios)
    {
        int cs_chip = (int)MK_HT_NODE_PROP_ELEM(\
                MK_HT_NODE_PROP_ELEM(W25QXX_NODE, cs_gpios, 0, 0), port_source, 0, 0);
        uint8_t cs_pin = (uint8_t)MK_HT_NODE_PROP_ELEM(W25QXX_NODE, cs_gpios, 0, 1);

        w25qxx_priv.cs_gpio = mk_gpio_chip_find(cs_chip);
        w25qxx_priv.cs_pin  = cs_pin;
        if (!w25qxx_priv.cs_gpio)
        {
            mk_printk("w25qxx: CS GPIO chip %d not found\n", cs_chip);
            goto err_deinit;
        }

        mk_gpio_pin_config_t pin_cfg = {
            .pin   = cs_pin,
            .mode  = GPIO_Mode_OUT,
            .otype = GPIO_OType_PP,
            .speed = GPIO_Speed_50MHz,
            .pupd  = GPIO_PuPd_NOPULL,
            .af    = 0,
        };
        ret = w25qxx_priv.cs_gpio->ops->configure_pin(
            w25qxx_priv.cs_gpio, &pin_cfg);
        if (ret < 0)
        {
            mk_printk("w25qxx: CS GPIO pin %u config failed: %d\n",
                   cs_pin, ret);
            goto err_deinit;
        }

        w25qxx_priv.cs_pin = cs_pin;

        /* CS 初始高电平（不选中） */
        w25qxx_cs_deassert();

        mk_printk("w25qxx: GPIO CS control enabled (%s pin %u)\n",
               cs_port, cs_pin);
    }
#endif

    /* 5. 读取 JEDEC ID，自动检测容量 */
    ret = w25qxx_detect_capacity(&capacity, &model);
    if (ret < 0)
    {
        capacity = (uint32_t)MK_HT_NODE_PROP_ELEM(W25QXX_NODE, size, 0, 0);
        mk_printk("w25qxx: using fallback capacity %u MB\n",
               (unsigned int)(MK_HT_NODE_PROP_ELEM(W25QXX_NODE, size, 0, 0) / (1024 * 1024)));
    }
    else
    {
        mk_printk("w25qxx: detected %s, capacity %u MB\n",
               model, (unsigned int)(capacity / (1024 * 1024)));
    }

    /* 6. 更新设备参数并注册 */
    w25qxx_priv.capacity   = capacity;
    w25qxx_dev.block_count = capacity / W25Q_BLOCK_SIZE;

    ret = mk_blkdev_register(&w25qxx_dev);
    if (ret < 0)
    {
        mk_printk("w25qxx: mk_blkdev_register failed: %d\n", ret);
        goto err_deinit;
    }

    /* 7. 初始化后检查写保护状态 */
    {
        uint8_t sr1;
        ret = w25qxx_read_status(W25Q_CMD_READ_STATUS1, &sr1);
        if (ret == 0 && (sr1 & W25Q_SR1_BP_MASK))
        {
            mk_printk("w25qxx: WARNING - block protection bits set "
                   "(SR1=0x%02X)\n", sr1);
            w25qxx_diagnose_write_protect();
        }
    }

    mk_printk("w25qxx: /dev/%s registered, %u blocks (%u KB each)\n",
           w25qxx_dev.name,
           (unsigned int)w25qxx_dev.block_count,
           (unsigned int)W25Q_BLOCK_SIZE / 1024);
    return;

err_deinit:
    w25qxx_priv.spi->ops->deinit(w25qxx_priv.spi);
    w25qxx_priv.spi = NULL;
}

/**
 * @brief 去初始化 — 反注册设备并释放 SPI 总线
 *
 * 该函数不会自动调用，需在热拔插或关机流程中手动调用。
 */
static void w25qxx_deinit(void)
{
    if (!w25qxx_priv.spi)
        return;

    mk_printk("w25qxx: deinit\n");

    /* 反注册块设备 */
    mk_blkdev_unregister(&w25qxx_dev);

    /* 去初始化 SPI 总线 */
    w25qxx_priv.spi->ops->deinit(w25qxx_priv.spi);
    w25qxx_priv.spi = NULL;

#if MK_HT_NODE_HAS_PROP(W25QXX_NODE, cs_gpios)
    w25qxx_priv.cs_gpio = NULL;
    w25qxx_priv.cs_pin  = 0;
#endif

    w25qxx_priv.capacity = 0;
}

MK_INIT_ONBOOT(w25qxx_init);

#endif /* CONFIG_DRV_W25QXX */
