/**
 * @file flash_write.c
 * @brief Bootloader 内部 Flash 写入 — 借鉴 FLASH_EraseSectorExt 实现
 *
 * 使用 CMSIS FLASH 寄存器结构 (FLASH->CR, FLASH->SR, ...)。
 * 支持均匀 4KB 扇区 (QEMU) 和混合 16/64/128KB 扇区 (真实 STM32F205)。
 */

#include "stm32f2xx.h"
#include "flash_write.h"

#ifndef CONFIG_FLASH_SECTOR_SIZE
#define CONFIG_FLASH_SECTOR_SIZE 0x1000
#endif

/* CR 清除掩码: PSIZE + SNB bits. 与 SECTOR_MASK_EXT 保持一致 */
#define CR_PSIZE_SNB_MASK  (~((uint32_t)0x0000C37F))

static FLASH_Status flash_wait(void)
{
    while (FLASH->SR & FLASH_SR_BSY) ;
    return FLASH_COMPLETE;
}

/**
 * @brief 擦除一个 Flash 扇区
 *
 * 借鉴 FLASH_EraseSectorExt: SNB[3:0]→CR[6:3], SNB[7:4]→CR[14:11].
 * Flash 基址由 CONFIG_SYS_TEXT_ADDR 决定。
 *
 * @param addr 扇区内任意地址
 */
int flash_erase_sector(uint32_t addr)
{
#ifndef CONFIG_SYS_TEXT_ADDR
#define CONFIG_SYS_TEXT_ADDR 0x08000000
#endif
    uint32_t sector = (addr - CONFIG_SYS_TEXT_ADDR) / CONFIG_FLASH_SECTOR_SIZE;

    /* 解锁 */
    FLASH->KEYR = 0x45670123;
    FLASH->KEYR = 0xCDEF89AB;

    flash_wait();

    /* 配置擦除: PSIZE = word (VoltageRange_3), SER=1, SNB 双区域放置 */
    FLASH->CR &= CR_PSIZE_SNB_MASK;
    FLASH->CR |= FLASH_PSIZE_WORD;

    uint32_t snb_val = ((sector & 0x0F) << 3) | ((sector & 0xF0) << (11 - 4));

    FLASH->CR &= ~(0x0FUL << 3 | 0x0FUL << 11);  /* 清除 SNB[3:0] + SNB[7:4] */
    FLASH->CR |= FLASH_CR_SER | snb_val;
    FLASH->CR |= FLASH_CR_STRT;

    flash_wait();

    FLASH->CR &= ~FLASH_CR_SER;
    FLASH->CR &= ~(0x0FUL << 3 | 0x0FUL << 11);

    /* 锁定 */
    FLASH->CR |= FLASH_CR_LOCK;

    return 0;
}

/**
 * @brief 按字编程 Flash (VoltageRange_3 = word parallelism)
 *
 * @param addr  目标地址 (必须已擦除)
 * @param data  数据指针
 * @param words 字数
 */
int flash_program_words(uint32_t addr, const uint32_t *data, uint32_t words)
{
    /* 解锁 */
    FLASH->KEYR = 0x45670123;
    FLASH->KEYR = 0xCDEF89AB;

    flash_wait();

    FLASH->CR &= CR_PSIZE_SNB_MASK;
    FLASH->CR |= FLASH_PSIZE_WORD | FLASH_CR_PG;

    for (uint32_t i = 0; i < words; i++) {
        *(volatile uint32_t *)addr = data[i];
        addr += 4;
        flash_wait();
    }

    FLASH->CR &= ~FLASH_CR_PG;

    /* 锁定 */
    FLASH->CR |= FLASH_CR_LOCK;

    return 0;
}
