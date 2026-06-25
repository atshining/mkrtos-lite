/**
 * @file upgrade_boot.c
 * @brief Bootloader 升级处理逻辑
 *
 * 在 jump2kernel() 之前调用，处理:
 *   1. cfg 读取和 boot_count 管理
 *   2. KERNEL_PENDING: 从 SPI flash 搬移新内核到 kernel 分区
 *   3. 内核损坏检测: 从 kernel_bak 或 kernel_golden 恢复
 */

#include <stdint.h>
#include "../inc/upgrade_flags.h"
#include "flash_write.h"
#include "spi_read_min.h"

extern void __attribute__((noreturn)) recovery_enter(void);

/* 地址常量 — 全部由 CONFIG 宏驱动 */
/* boot_sel + boot_a + boot_b = CONFIG_BOOTSEL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE * 2 */
#define BOOT_AREA_SIZE  (CONFIG_BOOTSEL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE * 2)
/* cfg_a + cfg_b = 2 * CFG_PART_SIZE (CFG_PART_SIZE = 4096, 定义在 upgrade_flags.h) */
#define CFG_AREA_SIZE   (CFG_PART_SIZE * 2)

#define FLASH_BASE      CONFIG_SYS_TEXT_ADDR
#define KERNEL_ADDR     (FLASH_BASE + BOOT_AREA_SIZE + CFG_AREA_SIZE)
#define KERNEL_SIZE     CONFIG_KNL_TEXT_SIZE
#define KERNEL_SECTOR_COUNT (KERNEL_SIZE / FLASH_SECTOR_SIZE)

#define CFG_A_ADDR      (FLASH_BASE + BOOT_AREA_SIZE)
#define CFG_B_ADDR      (FLASH_BASE + BOOT_AREA_SIZE + CFG_PART_SIZE)

/* SPI Flash 分区偏移 (以 block 0 为基址) */
#define SPI_KERNEL_BAK_OFFSET    0                     /* kernel_bak: 从 block 0 开始 */
#define SPI_KERNEL_GOLDEN_OFFSET CONFIG_KNL_TEXT_SIZE   /* kernel_bak 之后 */

#define SPI_BLOCK_SIZE  CFG_PART_SIZE  /* 4096 */

#ifndef CONFIG_FLASH_SECTOR_SIZE
#define CONFIG_FLASH_SECTOR_SIZE 0x1000
#endif
#define FLASH_SECTOR_SIZE CONFIG_FLASH_SECTOR_SIZE

static upgrade_cfg_t g_cfg;

/**
 * @brief 校验内核栈指针是否合法
 */
static int kernel_valid(void)
{
    uint32_t sp = *(volatile uint32_t *)KERNEL_ADDR;
    uint32_t pc = *(volatile uint32_t *)(KERNEL_ADDR + 4);

    /* 栈指针在 RAM 范围 */
    if (sp < CONFIG_SYS_DATA_ADDR ||
        sp > CONFIG_SYS_DATA_ADDR + CONFIG_SYS_DATA_SIZE)
        return 0;

    /* 复位向量 thumb bit 置位且在 Flash 范围 */
    if (!(pc & 1))
        return 0;
    pc &= ~1;  /* 清除 thumb bit 后比较地址范围 */
    if (pc < KERNEL_ADDR || pc >= KERNEL_ADDR + KERNEL_SIZE)
        return 0;

    return 1;
}

/**
 * @brief 从 SPI Flash 读取内核镜像并写入 kernel 分区
 *
 * @param spi_offset  SPI Flash 字节偏移
 * @param size        内核大小 (bytes)
 * @return 0=成功, -1=失败
 */
static int restore_kernel_from_spi(uint32_t spi_offset, uint32_t size)
{
    /* 使用 static 避免栈上 4KB 大数组 (bootloader 栈仅 ~4KB) */
    static uint32_t word_buf[SPI_BLOCK_SIZE / 4];
    uint32_t remaining = size;
    uint32_t flash_addr = KERNEL_ADDR;
    uint32_t spi_addr = spi_offset;

    if (size > KERNEL_SIZE)
        return -1;

    /* 擦除 kernel 分区 (仅擦除实际需要的扇区) */
    uint32_t sector_count = (size + FLASH_SECTOR_SIZE - 1) / FLASH_SECTOR_SIZE;
    if (sector_count > KERNEL_SECTOR_COUNT)
        sector_count = KERNEL_SECTOR_COUNT;
    for (uint32_t i = 0; i < sector_count; i++) {
        if (flash_erase_sector(KERNEL_ADDR + i * FLASH_SECTOR_SIZE) < 0)
            return -1;
    }

    /* 逐 block 写入 */
    while (remaining > 0) {
        uint32_t chunk = remaining > SPI_BLOCK_SIZE ? SPI_BLOCK_SIZE : remaining;
        uint32_t words = (chunk + 3) / 4;

        /* 从 SPI Flash 读 */
        spi_flash_read(spi_addr, (uint8_t *)word_buf, chunk);

        /* 写入内部 Flash */
        if (flash_program_words(flash_addr, word_buf, words) < 0)
            return -1;

        /* 读回校验 (逐字比较) */
        for (uint32_t j = 0; j < words; j++) {
            uint32_t expected = *(volatile uint32_t *)(flash_addr + j * 4);
            if (expected != word_buf[j])
                return -1;
        }

        remaining -= chunk;
        flash_addr += chunk;
        spi_addr += chunk;
    }

    return 0;
}

/**
 * @brief Bootloader 升级处理入口
 *
 * 由 start.c 在 jump2kernel() 前调用。
 * 返回后调用者执行 jump2kernel()。
 */
/**
 * @brief 在 bootloader 阶段写入 cfg 到 Flash
 *
 * 选择 seq 较小或 CRC 损坏的 cfg 槽位写入。
 * 每次写入前擦除目标扇区 (4KB 对齐)。
 */
static void cfg_write_to_flash(const upgrade_cfg_t *cfg)
{
    const upgrade_cfg_t *ca = (const upgrade_cfg_t *)CFG_A_ADDR;
    const upgrade_cfg_t *cb = (const upgrade_cfg_t *)CFG_B_ADDR;
    uint32_t target_addr;
    int va = upgrade_cfg_valid(ca);
    int vb = upgrade_cfg_valid(cb);

    /* 选择写入目标: 优先损坏的, 其次 seq 较小的 */
    if (!va)
        target_addr = CFG_A_ADDR;
    else if (!vb)
        target_addr = CFG_B_ADDR;
    else if (ca->seq <= cb->seq)
        target_addr = CFG_A_ADDR;
    else
        target_addr = CFG_B_ADDR;

    /* 擦除 → 写入 → 读回校验 */
    flash_erase_sector(target_addr);
    uint32_t words = (sizeof(upgrade_cfg_t) + 3) / 4;
    flash_program_words(target_addr, (const uint32_t *)cfg, words);

    /* 读回校验: 确保 Flash 写入成功 (B2 fix) */
    const upgrade_cfg_t *verify = (const upgrade_cfg_t *)target_addr;
    if (!upgrade_cfg_valid(verify))
        flash_program_words(target_addr, (const uint32_t *)cfg, words); /* retry once */
}

void upgrade_boot_process(void)
{
    int valid_a, valid_b;
    const upgrade_cfg_t *cfg_src;
    uint32_t pending_size, pending_crc;
    int ret;
    int cfg_modified = 0;

    /* 初始化 SPI 读取 (用于 kernel_bak/kernel_golden 访问) */
    spi_read_init();

    /* 读取 cfg 双分区 */
    {
        const upgrade_cfg_t *ca = (const upgrade_cfg_t *)CFG_A_ADDR;
        const upgrade_cfg_t *cb = (const upgrade_cfg_t *)CFG_B_ADDR;

        valid_a = upgrade_cfg_valid(ca);
        valid_b = upgrade_cfg_valid(cb);

        if (valid_a && valid_b)
            cfg_src = (ca->seq >= cb->seq) ? ca : cb;
        else if (valid_a)
            cfg_src = ca;
        else if (valid_b)
            cfg_src = cb;
        else
            cfg_src = ((const upgrade_cfg_t *)0); /* 无效 */
    }

    /* 如果 cfg 无效，尝试直接启动现有内核 */
    if (!cfg_src) {
        if (kernel_valid())
            return;      /* 内核 OK，直接启动 */
        /* 内核也无效 — 无法恢复，进入 recovery */
        recovery_enter();
    }

    /* 复制 cfg 到 RAM (后续需要修改) */
    {
        const uint32_t *src = (const uint32_t *)cfg_src;
        uint32_t *dst = (uint32_t *)&g_cfg;
        for (int i = 0; i < (int)sizeof(upgrade_cfg_t) / 4; i++)
            dst[i] = src[i];
    }

    /* boot_count 管理 — 只有超过阈值或需要恢复时才写 cfg (B7 fix) */
    g_cfg.boot_count++;
    if (g_cfg.boot_count > g_cfg.boot_max_retries) {
        cfg_modified = 1;
        g_cfg.last_error = UPGRADE_ERR_BOOT_COUNT;
        g_cfg.boot_count = 0;

        /* 检查内核是否有效 */
        if (!kernel_valid()) {
            /* 内核损坏，尝试从备份恢复 */
            /* 优先: kernel_bak → kernel_golden */
            ret = restore_kernel_from_spi(SPI_KERNEL_BAK_OFFSET, KERNEL_SIZE);
            if (ret < 0) {
                /* kernel_bak 也失败，尝试 kernel_golden */
                ret = restore_kernel_from_spi(SPI_KERNEL_GOLDEN_OFFSET, KERNEL_SIZE);
                if (ret < 0) {
                    /* 都无法恢复，进入 UART 恢复模式 */
                    recovery_enter();
                }
            }
            if (ret == 0) {
                g_cfg.last_error = UPGRADE_ERR_NONE;
                g_cfg.kernel_flags &= ~KERNEL_FLAG_PENDING;
            }
        }
    }

    /* 处理 KERNEL_PENDING */
    if (g_cfg.kernel_flags & KERNEL_FLAG_PENDING) {
        pending_size = g_cfg.pending_kernel_sz;
        pending_crc  = g_cfg.pending_kernel_crc;

        /* 从 SPI Flash kernel_golden 偏移读取新内核并写入 */
        ret = restore_kernel_from_spi(SPI_KERNEL_GOLDEN_OFFSET, pending_size);
        if (ret < 0) {
            /* 写入失败，从 kernel_bak 恢复旧内核 */
            g_cfg.last_error = UPGRADE_ERR_RESTORE_FAIL;
            restore_kernel_from_spi(SPI_KERNEL_BAK_OFFSET, KERNEL_SIZE);
        } else {
            /* 升级成功 */
            g_cfg.kernel_version = g_cfg.pending_kernel_ver;
            g_cfg.last_error = UPGRADE_ERR_NONE;
        }

        g_cfg.kernel_flags &= ~KERNEL_FLAG_PENDING;
        g_cfg.pending_kernel_ver = 0;
        g_cfg.pending_kernel_sz  = 0;
        g_cfg.pending_kernel_crc = 0;
    }

    /* 更新 CRC 并写回 cfg */
    if (cfg_modified) {
        g_cfg.cfg_crc = upgrade_cfg_calc_crc(&g_cfg);
        cfg_write_to_flash(&g_cfg);
    }
}
