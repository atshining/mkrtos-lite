/**
 * @file flash_stm32f2xx.c
 * @author ATShining (1358745329@qq.com)
 * @brief STM32F205RFT6 内部 Flash 块设备驱动
 * @version 0.1
 * @date 2026-06-16
 *
 * @copyright Copyright (c) 2026
 *
 * 将 STM32F2xx 内部 Flash 暴露为 blkdev 设备，供 LittleFS 等文件系统使用。
 *
 * 硬件背景：
 *   STM32F205RFT6: 768KB Flash, 基址 0x08000000
 *   block_size = 16KB（统一逻辑块大小）
 *
 * 扇区布局：
 *   Sector 0:  16KB  0x0800_0000 - 0x0800_3FFF
 *   Sector 1:  16KB  0x0800_4000 - 0x0800_7FFF
 *   Sector 2:  16KB  0x0800_8000 - 0x0800_BFFF
 *   Sector 3:  16KB  0x0800_C000 - 0x0800_FFFF
 *   Sector 4:  64KB  0x0801_0000 - 0x0801_FFFF
 *   Sector 5: 128KB  0x0802_0000 - 0x0803_FFFF
 *   Sector 6: 128KB  0x0804_0000 - 0x0805_FFFF
 *   Sector 7: 128KB  0x0806_0000 - 0x0807_FFFF
 *   Sector 8: 128KB  0x0808_0000 - 0x0809_FFFF
 *   Sector 9: 128KB  0x080A_0000 - 0x080B_FFFF
 *
 * 内存布局：
 *   0x0800_0000 ─ Bootloader + Kernel（不可用）
 *   0x0801_2000 ─ LittleFS 分区起点（约 sector 4 中部）
 *   0x080B_FFFF ─ Flash 末尾
 *
 * 使用方式：
 *   1. 注册设备: blkdev_register(&flash_dev);
 *   2. 挂载: vfs_mount_ext("/data", "littlefs", "flash0", 0);
 *   3. 查看: ls /dev/flash0
 */

#include <util.h>
#if IS_ENABLED(CONFIG_DRV_FLASH_STM32F2XX)

#include <blkdev.h>
#include <auto_call.h>
#include <err.h>
#include <string.h>

#include <stm32f2xx_flash.h>

/* ================================================================
 * Flash 几何参数
 * ================================================================ */

#define FLASH_BASE          ((uint32_t)0x08000000)
#define FLASH_SIZE          (768 * 1024)   /* STM32F205RFT6: 768KB */

/*
 * block_size = 最小扇区大小 = 16KB
 *
 * 大扇区（64KB/128KB）拆分为多个逻辑块。
 * 擦除操作需正确处理跨扇区边界：当擦除的逻辑块位于大扇区内部时，
 * 需要擦除整个物理扇区（会同时擦除相邻逻辑块），这是 Flash 的固有限制。
 * LittleFS 对此有良好的容错能力。
 */
#define FLASH_BLOCK_SIZE    (16 * 1024)

#define FLASH_SECTOR_NUM    10

/*
 * 可用区域起始地址。
 * 默认从 Sector 4 后半部分开始，给 Bootloader + Kernel 预留空间。
 * 可通过 ioctl BLKDEV_IOC_SET_START 动态调整。
 */
#ifndef CONFIG_FLASH_START_BLOCK
#define CONFIG_FLASH_START_BLOCK 4
#endif

/* ================================================================
 * 扇区描述表
 * ================================================================ */

typedef struct flash_sector_info {
    uint32_t base_addr;      /* 起始地址 */
    uint32_t size;           /* 扇区大小（字节） */
    uint16_t sector_num;     /* STM32 HAL 扇区编号 */
} flash_sector_info_t;

static const flash_sector_info_t sector_table[FLASH_SECTOR_NUM] = {
    { 0x08000000, 16 * 1024,  FLASH_Sector_0  },
    { 0x08004000, 16 * 1024,  FLASH_Sector_1  },
    { 0x08008000, 16 * 1024,  FLASH_Sector_2  },
    { 0x0800C000, 16 * 1024,  FLASH_Sector_3  },
    { 0x08010000, 64 * 1024,  FLASH_Sector_4  },
    { 0x08020000, 128 * 1024, FLASH_Sector_5  },
    { 0x08040000, 128 * 1024, FLASH_Sector_6  },
    { 0x08060000, 128 * 1024, FLASH_Sector_7  },
    { 0x08080000, 128 * 1024, FLASH_Sector_8  },
    { 0x080A0000, 128 * 1024, FLASH_Sector_9  },
};

/* ================================================================
 * Flash 驱动私有数据
 * ================================================================ */

typedef struct flash_dev_priv {
    uint32_t base_addr;       /* 起始地址 */
    uint32_t start_block;     /* 第一个可用逻辑块号（相对扇区表） */
} flash_dev_priv_t;

static flash_dev_priv_t flash_priv;

/* ================================================================
 * 辅助函数
 * ================================================================ */

/**
 * @brief 将逻辑块号转换为物理地址
 */
static inline uint32_t flash_block_to_addr(uint32_t block)
{
    return flash_priv.base_addr + (block * FLASH_BLOCK_SIZE);
}

/**
 * @brief 将物理地址转换为物理扇区索引
 *
 * @return int 扇区索引 (0~9)，-1 表示地址无效
 */
static int flash_addr_to_sector(uint32_t addr)
{
    int i;
    for (i = 0; i < FLASH_SECTOR_NUM; i++)
    {
        uint32_t sector_end = sector_table[i].base_addr + sector_table[i].size;
        if (addr >= sector_table[i].base_addr && addr < sector_end)
        {
            return i;
        }
    }
    return -1;
}

/**
 * @brief 检查逻辑块是否有效
 */
static inline int flash_block_valid(uint32_t block)
{
    uint32_t addr = flash_block_to_addr(block);
    uint32_t max_addr = flash_block_to_addr(flash_priv.start_block + FLASH_SIZE / FLASH_BLOCK_SIZE);
    return (addr >= flash_block_to_addr(flash_priv.start_block) &&
            addr < max_addr);
}

/* ================================================================
 * blkdev_ops 实现
 * ================================================================ */

/**
 * @brief Flash 读取 — 内存映射直接访问
 */
static int flash_read(void *priv, uint32_t block, uint32_t off,
                      void *buf, uint32_t size)
{
    (void)priv;

    if (!buf || !flash_block_valid(block))
    {
        return -EINVAL;
    }

    uint32_t addr = flash_block_to_addr(block) + off;

    /* 边界检查：确保不超出一个逻辑块 */
    if (off + size > FLASH_BLOCK_SIZE)
    {
        return -EINVAL;
    }

    memcpy(buf, (const void *)addr, size);
    return 0;
}

/**
 * @brief Flash 写入 — 按字编程，需先解锁
 *
 * STM32F2xx Flash 编程：
 *   1. FLASH_Unlock()
 *   2. FLASH_ProgramWord() 逐字写入
 *   3. FLASH_Lock()
 *
 * 注意：写入前块必须已被擦除（全 0xFF）
 */
static int flash_write(void *priv, uint32_t block, uint32_t off,
                       const void *buf, uint32_t size)
{
    (void)priv;
    uint32_t i, word_count;

    if (!buf || !flash_block_valid(block))
    {
        return -EINVAL;
    }

    if (off + size > FLASH_BLOCK_SIZE)
    {
        return -EINVAL;
    }

    uint32_t addr = flash_block_to_addr(block) + off;

    FLASH_Unlock();

    /* 按字（4 字节）对齐编程 */
    const uint32_t *words = (const uint32_t *)buf;
    word_count = size / 4;

    for (i = 0; i < word_count; i++)
    {
        if (FLASH_ProgramWord(addr + i * 4, words[i]) != FLASH_COMPLETE)
        {
            FLASH_Lock();
            return -EIO;
        }
    }

    /* 处理尾部不足 4 字节的部分 */
    uint32_t remaining = size % 4;
    if (remaining > 0)
    {
        /* 读取当前字，合并未对齐尾部 */
        uint32_t last_word = *(volatile uint32_t *)(addr + word_count * 4);
        const uint8_t *tail = (const uint8_t *)buf + word_count * 4;

        for (i = 0; i < remaining; i++)
        {
            ((uint8_t *)&last_word)[i] = tail[i];
        }

        if (FLASH_ProgramWord(addr + word_count * 4, last_word) != FLASH_COMPLETE)
        {
            FLASH_Lock();
            return -EIO;
        }
    }

    FLASH_Lock();
    return 0;
}

/**
 * @brief Flash 擦除 — 查找物理扇区并擦除
 *
 * 注意：由于使用统一 16KB block_size，大扇区中的逻辑块擦除
 * 会擦除整个物理扇区。LittleFS 通过磨损均衡机制处理此情况。
 */
static int flash_erase(void *priv, uint32_t block)
{
    (void)priv;

    if (!flash_block_valid(block))
    {
        return -EINVAL;
    }

    uint32_t addr = flash_block_to_addr(block);
    int sector_idx = flash_addr_to_sector(addr);
    if (sector_idx < 0)
    {
        return -EINVAL;
    }

    FLASH_Unlock();
    FLASH_ClearFlag(FLASH_FLAG_EOP | FLASH_FLAG_OPERR |
                    FLASH_FLAG_WRPERR | FLASH_FLAG_PGAERR |
                    FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);

    FLASH_Status status = FLASH_EraseSector(
        sector_table[sector_idx].sector_num,
        VoltageRange_3); /* 2.7V - 3.6V */

    FLASH_Lock();

    return (status == FLASH_COMPLETE) ? 0 : -EIO;
}

/**
 * @brief Flash 同步 — DSB + ISB 确保写入完成
 */
static int flash_sync(void *priv)
{
    (void)priv;
    __DSB();
    __ISB();
    return 0;
}

/**
 * @brief Flash IO 控制
 *
 * 支持的命令：
 *   BLKDEV_IOC_GET_GEOM — 获取设备几何信息
 *   BLKDEV_IOC_SET_START — 设置起始逻辑块
 */
#define BLKDEV_IOC_GET_GEOM   0x01
#define BLKDEV_IOC_SET_START  0x02

typedef struct blkdev_geom {
    uint32_t block_size;
    uint32_t block_count;
    uint32_t read_size;
    uint32_t write_size;
} blkdev_geom_t;

static int flash_ioctl(void *priv, int cmd, void *arg)
{
    flash_dev_priv_t *fp = (flash_dev_priv_t *)priv;

    switch (cmd)
    {
    case BLKDEV_IOC_GET_GEOM:
        if (!arg) return -EINVAL;
        {
            blkdev_geom_t *geom = (blkdev_geom_t *)arg;
            geom->block_size = FLASH_BLOCK_SIZE;
            geom->block_count = FLASH_SIZE / FLASH_BLOCK_SIZE - fp->start_block;
            geom->read_size  = 1;  /* 内存映射，字节粒度读取 */
            geom->write_size = 4;  /* STM32 按字编程 */
        }
        return 0;

    case BLKDEV_IOC_SET_START:
        if (!arg) return -EINVAL;
        fp->start_block = *(const uint32_t *)arg;
        return 0;

    default:
        return -ENOSYS;
    }
}

/* ================================================================
 * blkdev_ops 实例
 * ================================================================ */

static const blkdev_ops_t flash_ops = {
    .read  = flash_read,
    .write = flash_write,
    .erase = flash_erase,
    .sync  = flash_sync,
    .ioctl = flash_ioctl,
};

/* ================================================================
 * blkdev_t 设备实例
 * ================================================================ */

static blkdev_t flash_dev = {
    .name        = "flash0",
    .priv        = &flash_priv,
    .ops         = &flash_ops,
    .block_size  = FLASH_BLOCK_SIZE,
    .block_count = 0,   /* 在 flash_init 中动态计算 */
    .read_size   = 1,   /* 字节粒度读取 */
    .write_size  = 4,   /* 按字编程 */
};

/* ================================================================
 * 初始化
 * ================================================================ */

static void flash_init(void)
{
    /* 初始化私有数据 */
    flash_priv.base_addr  = FLASH_BASE;
    flash_priv.start_block = CONFIG_FLASH_START_BLOCK;

    /* 计算可用块数 */
    uint32_t total_blocks = FLASH_SIZE / FLASH_BLOCK_SIZE;
    flash_dev.block_count = total_blocks - flash_priv.start_block;

    /* 注册块设备 */
    blkdev_register(&flash_dev);
}

INIT_ONBOOT(flash_init);

#endif /* CONFIG_DRV_FLASH_STM32F2XX */
