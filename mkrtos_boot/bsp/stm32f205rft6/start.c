
#include "mk_sys.h"
#include <util.h>
#include <boot_info.h>

//! 内核镜像的开始地址
#define KERNEL_IMG_START_ADDR (CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSTRAP_TEXT_SIZE)

/*
 * Flash 分区表 (STM32F205RFT6, 768KB Flash, block_size=16KB, 共48块)
 *
 * Flash 物理布局:
 *   Sector 0-3: 4x16KB =  64KB  (0x0800_0000 ~ 0x0800_FFFF)
 *   Sector 4:   1x64KB =  64KB  (0x0801_0000 ~ 0x0801_FFFF)
 *   Sector 5-9: 5x128KB= 640KB  (0x0802_0000 ~ 0x080B_FFFF)
 *
 * 逻辑块 (16KB):
 *   block 0:      sector 0     (bootstrap)
 *   block 1-32:   sector 0-4   (kernel, 512KB)
 *   block 33-40:  sector 5-6   (appfs, 128KB)
 *   block 41-47:  sector 7-9   (littlefs, 112KB)
 *
 * 分区定义:
 *   boot:      1 block   (16KB)
 *   kernel:    32 blocks (512KB, CONFIG_KNL_TEXT_SIZE)
 *   appfs:     8 blocks  (128KB, CONFIG_APPFS_TEXT_SIZE)
 *   littlefs:  7 blocks  (112KB, 剩余空间)
 *
 * 总计: 1 + 32 + 8 + 7 = 48 blocks = 768KB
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
                .block_size = 16384,        /* 16KB 统一逻辑块 */
                .block_count = 48,          /* 768KB / 16KB = 48*/
                .read_size  = 1,            /* 内存映射，字节粒度读 */
                .write_size = 4,            /* STM32 按字（4B）编程 */
                .dev_idx    = 0,
            },
        },
        .dev_num = 1,

        /* 分区条目（unit: logical block, 16KB） */
        .entries = {
            {
                .name        = "boot",
                .dev_idx     = 0,
                .start_block = 0,
                .block_count = CONFIG_BOOTSTRAP_TEXT_SIZE / 16384,
            },
            {
                .name        = "kernel",
                .dev_idx     = 0,
                .start_block = CONFIG_BOOTSTRAP_TEXT_SIZE / 16384,
                .block_count = CONFIG_KNL_TEXT_SIZE / 16384,
            },
            {
                .name        = "appfs",
                .dev_idx     = 0,
                .start_block = (CONFIG_KNL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE) / 16384,
                .block_count = CONFIG_APPFS_TEXT_SIZE / 16384,
            },
            {
                .name        = "littlefs",
                .dev_idx     = 0,
                .start_block = (CONFIG_KNL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE + CONFIG_APPFS_TEXT_SIZE) / 16384,
                .block_count = 48 - (CONFIG_BOOTSTRAP_TEXT_SIZE + CONFIG_KNL_TEXT_SIZE + CONFIG_APPFS_TEXT_SIZE) / 16384,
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
