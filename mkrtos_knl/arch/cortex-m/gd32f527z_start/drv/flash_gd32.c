/*
 * flash_gd32.c — GD32F5xx (GD32F527) internal flash block device driver
 *
 * Exposes on-chip flash as /dev/flash0 via mk_blkdev_ops_t.
 * Erase uses 4KB page erase (fmc_page_erase), programming uses
 * 32-bit word write (fmc_word_program). Read is memcpy from flash.
 *
 * Compatible: gd,gd32-fmc-flash
 */

#define MK_HT_COMPAT  gd_gd32_fmc_flash
#include "htree/mk_hardtree_driver.h"

#include <types.h>
#include <blkdev.h>
#include <auto_call.h>
#include <err.h>
#include <string.h>
#include <gd32f527_fmc.h>

#if IS_ENABLED(CONFIG_DRV_FLASH_GD32)

/* GPIO port base for FMC unlock key write (not periph, a scratch register) */

/* Set the erase/program start bit in FMC_CTL until done */
static inline void fmc_wait_busy(void)
{
    while (fmc_flag_get(FMC_FLAG_BUSY)) { ; }
}

static int flash_read(void *priv, uint32_t block, uint32_t off,
                       void *buf, uint32_t size)
{
    (void)priv;
    uint32_t addr = CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSEL_TEXT_SIZE
                    + CONFIG_BOOTSTRAP_TEXT_SIZE * 2 + CONFIG_CFG_TEXT_SIZE * 2
                    + block * 4096U + off;
    memcpy(buf, (const void *)(uintptr_t)addr, size);
    return 0;
}

static int flash_write(void *priv, uint32_t block, uint32_t off,
                        const void *buf, uint32_t size)
{
    (void)priv;
    uint32_t addr = CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSEL_TEXT_SIZE
                    + CONFIG_BOOTSTRAP_TEXT_SIZE * 2 + CONFIG_CFG_TEXT_SIZE * 2
                    + block * 4096U + off;
    uint32_t i;

    fmc_unlock();
    for (i = 0; i < size; i += 4)
    {
        uint32_t word = 0xFFFFFFFFU;
        uint32_t rem   = size - i;
        uint32_t copy  = (rem < 4U) ? rem : 4U;

        memcpy(&word, (const uint8_t *)buf + i, copy);
        fmc_word_program(addr + i, word);
        fmc_wait_busy();
        fmc_flag_clear(FMC_FLAG_END);
    }
    fmc_lock();
    return 0;
}

static int flash_erase(void *priv, uint32_t block)
{
    (void)priv;
    uint32_t addr = CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSEL_TEXT_SIZE
                    + CONFIG_BOOTSTRAP_TEXT_SIZE * 2 + CONFIG_CFG_TEXT_SIZE * 2
                    + block * 4096U;

    fmc_unlock();
    fmc_flag_clear(FMC_FLAG_END);
    fmc_page_erase(addr);
    fmc_wait_busy();
    fmc_flag_clear(FMC_FLAG_END);
    fmc_lock();
    return 0;
}

static int flash_sync(void *priv)
{
    (void)priv;
    return 0;
}

static int flash_ioctl(void *priv, int cmd, void *arg)
{
    (void)priv;
    if (cmd == MK_BLKDEV_IOC_GET_GEOM && arg)
    {
        mk_blkdev_geom_t *geom = (mk_blkdev_geom_t *)arg;
        geom->block_size  = 4096;
        geom->block_count = CONFIG_KNL_TEXT_SIZE / 4096U;
        geom->read_size   = 1;
        geom->write_size  = 4;
    }
    return 0;
}

static const mk_blkdev_ops_t flash_ops = {
    .read  = flash_read,
    .write = flash_write,
    .erase = flash_erase,
    .sync  = flash_sync,
    .ioctl = flash_ioctl,
};

static mk_blkdev_t flash_dev = {
    .name         = "flash0",
    .ops          = &flash_ops,
    .block_size   = 4096,
    .block_count  = CONFIG_KNL_TEXT_SIZE / 4096U,
    .read_size    = 1,
    .write_size   = 4,
};

static void flash_gd32_init(void)
{
    mk_blkdev_register(&flash_dev);
}
MK_INIT_ONBOOT(flash_gd32_init);

#endif /* CONFIG_DRV_FLASH_GD32 */
