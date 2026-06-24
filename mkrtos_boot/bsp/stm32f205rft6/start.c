
#include "mk_sys.h"
#include <util.h>
#include <boot_info.h>

#define FLASH_TOTAL_BLOCKS (CONFIG_SYS_TEXT_SIZE / 4096)
//! 内核镜像的开始地址
#define KERNEL_IMG_START_ADDR (CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSTRAP_TEXT_SIZE)

/*
 * Flash 分区表 (STM32F205RFT6: 768KB Flash, QEMU: 1MB Flash, block_size=4KB)
 *
 * Flash 物理布局 (统一 4KB 扇区):
 *   Block 0-3:      4×4KB = 16KB   Bootloader
 *   Block 4-131:    128×4KB=512KB  Kernel
 *   Block 132-187:  56×4KB=224KB  AppFS
 *   Block 188+:     剩余空间        LittleFS
 *
 * 分区定义 (单位: 4KB block):
 *   boot:      4 blocks   (16KB)
 *   kernel:    128 blocks (512KB, CONFIG_KNL_TEXT_SIZE)
 *   appfs:     CONFIG_APPFS_TEXT_SIZE / 4096 blocks
 *   littlefs:  剩余空间
 *
 * 总块数由 CONFIG_SYS_TEXT_SIZE / 4096 决定（QEMU 1MB=256 块，真实芯片 768KB=192 块）
 */

static boot_info_t boot_info = {
    .flash = {
        .flash_list = {
            {
                .addr = CONFIG_SYS_TEXT_ADDR,
                .size = CONFIG_SYS_TEXT_SIZE,
                .is_sys_mem = 1,
                .speed = 0,
            },
        },
        .flash_num = 1,
    },
    .mem = {
        .mem_list = {
            {
                .addr = CONFIG_SYS_DATA_ADDR,
                .size = CONFIG_SYS_DATA_SIZE,
                .is_sys_mem = 1,
                .speed = 0,
            }
        },
        .mem_num = 1,
    },

    /* ================================================================
     * 分区表 — 替代原来的 flash_layer
     * ================================================================ */
    .part_table = {
        /* 设备描述 */
        .devs = {
            {
                .name       = "flash0",
                .block_size = 4096,         /* 4KB 统一逻辑块 */
                .block_count = FLASH_TOTAL_BLOCKS,         /* CONFIG_SYS_TEXT_SIZE / 4096 */
                .read_size  = 1,            /* 内存映射，字节粒度读 */
                .write_size = 4,            /* STM32 按字（4B）编程 */
                .dev_idx    = 0,
            },
        },
        .dev_num = 1,

        /* 分区条目（unit: 4KB logical block） */
        .entries = {
            {
                .name        = "boot",
                .dev_idx     = 0,
                .start_block = 0,
                .block_count = CONFIG_BOOTSTRAP_TEXT_SIZE / 4096,
            },
            {
                .name        = "kernel",
                .dev_idx     = 0,
                .start_block = CONFIG_BOOTSTRAP_TEXT_SIZE / 4096,
                .block_count = CONFIG_KNL_TEXT_SIZE / 4096,
            },
            {
                .name        = "appfs",
                .dev_idx     = 0,
                .start_block = (CONFIG_KNL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE) / 4096,
                .block_count = CONFIG_APPFS_TEXT_SIZE / 4096,
            },
            {
                .name        = "littlefs",
                .dev_idx     = 0,
                .start_block = (CONFIG_KNL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE + CONFIG_APPFS_TEXT_SIZE) / 4096,
                .block_count = FLASH_TOTAL_BLOCKS - (CONFIG_BOOTSTRAP_TEXT_SIZE + CONFIG_KNL_TEXT_SIZE + CONFIG_APPFS_TEXT_SIZE) / 4096,
            }
        },
        .part_num = 4,
    },
};

static void mem_init(void)
{
    /*Nothing.*/
}

void jump2kernel(void)
{
    uint32_t jump_addr;

    mem_init();
    //!< 检查栈顶地址是否合法,即检查此段Flash中是否已有APP程序
    if (((*(__IO uint32_t *)KERNEL_IMG_START_ADDR) & 0x2FFE0000) == CONFIG_SYS_DATA_ADDR)
    {
        __set_PRIMASK(1);

        /* disable and clean up all interrupts. */
        {
            int i;

            for (i = 0; i < 8; i++)
            {
                /* disable interrupts. */
                NVIC->ICER[i] = 0xFFFFFFFF;

                /* clean up interrupts flags. */
                NVIC->ICPR[i] = 0xFFFFFFFF;
            }
        }

        /* reset register values */
        __set_BASEPRI(0);
        __set_FAULTMASK(0);

        /* initialize main stack pointer */
        // __set_MSP(*(__IO uint32_t *)KERNEL_IMG_START_ADDR);
        __set_CONTROL(0);

        __ISB();

        __disable_irq();

        /* Set new vector table pointer */
        jump_addr = *(__IO uint32_t *)(KERNEL_IMG_START_ADDR + 4);
        _main = (void *)jump_addr;

        _main(&boot_info);
    }
}
