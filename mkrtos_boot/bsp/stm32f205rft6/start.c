
#include "mk_sys.h"
#include <util.h>
#include <boot_info.h>

//! 内核镜像的开始地址
#define KERNEL_IMG_START_ADDR (CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSTRAP_TEXT_SIZE)

/*
 * Flash 分区表示例 (STM32F205RFT6, 768KB Flash, block_size=16KB)
 *
 * Flash 物理布局:
 *   Sector 0-3: 4x16KB =  64KB  (0x0800_0000 ~ 0x0800_FFFF)
 *   Sector 4:   1x64KB =  64KB  (0x0801_0000 ~ 0x0801_FFFF)
 *   Sector 5-9: 5x128KB= 640KB  (0x0802_0000 ~ 0x080B_FFFF)
 *
 * 逻辑块 (16KB):
 *   block 0-3:   sector 0-3  (bootstrap + kernel)
 *   block 4-7:   sector 4    (kernel 尾部 + bootfs 起始)
 *   block 8-15:  sector 5    (bootfs)
 *   block 16-23: sector 6    (app)
 *   block 24-31: sector 7    (littlefs)
 *   block 32-39: sector 8    (littlefs 续)
 *   block 40-44: sector 9    (config)
 *
 * 分区定义:
 *   bootstrap:  blocks 1
 *   kernel:     blocks 2
 *   littlefs:   blocks 20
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
                .start_block = 1,
                .block_count = CONFIG_KNL_TEXT_SIZE / 16384,
            },
            {
                .name        = "littlefs",
                .dev_idx     = 0,
                .start_block = (CONFIG_KNL_TEXT_SIZE / 16384) + (CONFIG_BOOTSTRAP_TEXT_SIZE / 16384),
                .block_count = 20,
            }
        },
        .part_num = 3,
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
