
#include "mk_sys.h"
#include <util.h>
#include <boot_info.h>

/* bootloader 升级处理 (upgrade_boot.c) */
extern void upgrade_boot_process(void);

//! cfg 分区大小 (每个 4KB)
#define CFG_PART_SIZE 0x1000
//! boot 区域 = boot_sel + boot_a + boot_b
#define BOOT_AREA_SIZE (CONFIG_BOOTSEL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE * 2)
//! 内核镜像的开始地址 = Flash基址 + boot区域 + cfg双分区
#define KERNEL_IMG_START_ADDR (CONFIG_SYS_TEXT_ADDR + BOOT_AREA_SIZE + CFG_PART_SIZE * 2)

/*
 * Flash 分区配置由 mkrtos_configs/netduino2_partitions.csv 定义，
 * 通过 mkrtos_tool/partition_gen/gen_partition_table.py 生成
 * partition_table.inc 初始化器。
 *
 * 修改分区布局时请编辑 CSV 文件，无需修改此文件。
 * 必须时const类型，代码要放到.text中
 */

static const boot_info_t boot_info = {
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
     * 分区表 — 由 gen_partition_table.py 从 CSV 生成
     * ================================================================ */
    .part_table =
#include "partition_table.inc"
    ,
};

static void mem_init(void)
{
    /*Nothing.*/
}

void jump2kernel(void)
{
    uint32_t jump_addr;

    mem_init();

#if IS_ENABLED(CONFIG_UPGRADE)
    /* 执行升级处理 (KERNEL_PENDING 搬移 / 内核恢复 / boot_count) */
    upgrade_boot_process();
#endif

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
