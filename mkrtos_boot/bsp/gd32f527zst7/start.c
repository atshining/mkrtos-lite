/*
 * start.c — GD32F527ZST7 bootloader entry point (mkrtos boot BSP)
 *
 * 参照 mkrtos_boot/bsp/stm32f205rft6/start.c 实现。
 * 在 GD32F527 (Cortex-M33 / ARMv8-M) 上提供:
 *   - boot_info 结构（flash/memory 描述 + 分区表）
 *   - jump2kernel() — 校验内核镜像、关中断、跳转
 *   - main() — SDK startup 调用入口
 */

#include "mk_sys.h"
#include <util.h>
#include <boot_info.h>

/* bootloader 升级处理 (upgrade_boot.c) */
extern void upgrade_boot_process(void);

/* cfg 分区大小 */
#define CFG_PART_SIZE  CONFIG_CFG_TEXT_SIZE
/* boot 区域 = boot_sel + boot_a + boot_b */
#define BOOT_AREA_SIZE (CONFIG_BOOTSEL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE * 2)
/* 内核镜像开始地址 = Flash基址 + boot区域 + cfg双分区 */
#define KERNEL_IMG_START_ADDR (CONFIG_SYS_TEXT_ADDR + BOOT_AREA_SIZE + CFG_PART_SIZE * 2)

/*
 * boot_info 是 const 数据，由分区表生成器填充分区信息。
 * 此结构体传给内核，内核据此获取 flash/memory/partition 几何。
 */
static const boot_info_t boot_info = {
    .flash = {
        .flash_list = {
            {
                .addr       = CONFIG_SYS_TEXT_ADDR,
                .size       = CONFIG_SYS_TEXT_SIZE,
                .is_sys_mem = 1,
                .speed      = 0,
            },
        },
        .flash_num = 1,
    },
    .mem = {
        .mem_list = {
            {
                .addr       = CONFIG_SYS_DATA_ADDR,
                .size       = CONFIG_SYS_DATA_SIZE,
                .is_sys_mem = 1,
                .speed      = 0,
            },
        },
        .mem_num = 1,
    },
    /*
     * 分区表由 gen_partition_table.py 从 CSV 生成，
     * #include 直接内联为 C 结构体初始化器。
     */
    .part_table =
#include "partition_table.inc"
    ,
};

static void mem_init(void)
{
    /* Nothing. */
}

void jump2kernel(void)
{
    uint32_t jump_addr;

    mem_init();

#if IS_ENABLED(CONFIG_UPGRADE)
    /* 执行升级处理 (KERNEL_PENDING 搬移 / 内核恢复 / boot_count) */
    upgrade_boot_process();
#endif

    /*
     * 检查内核镜像首字（栈顶地址）是否在 SRAM 范围内。
     * 这种方式不需要魔数，仅靠地址范围判断镜像是否有效。
     */
    if (((*(__IO uint32_t *)KERNEL_IMG_START_ADDR) & 0x2FFE0000) == CONFIG_SYS_DATA_ADDR)
    {
        int i;

        __set_PRIMASK(1);

        /* 禁用并清除所有 NVIC 中断 */
        for (i = 0; i < 8; i++)
        {
            NVIC->ICER[i] = 0xFFFFFFFF;
            NVIC->ICPR[i] = 0xFFFFFFFF;
        }

        /* 复位 CPU 寄存器 */
        __set_BASEPRI(0);
        __set_FAULTMASK(0);
        __set_CONTROL(0);
        __ISB();
        __disable_irq();

        /* 指向内核向量表 */
        SCB->VTOR = KERNEL_IMG_START_ADDR;

        /* 内核 Reset_Handler 地址 = 向量表[1] */
        jump_addr = *(__IO uint32_t *)(KERNEL_IMG_START_ADDR + 4);
        _main = (void *)jump_addr;

        /* 跳转到内核，传入 boot_info */
        _main(&boot_info);
    }

    /* 内核镜像无效，死循环等待看门狗复位 */
    while (1) { }
}

/*
 * SDK startup 调用 main() → boot/main.c 实现, 调用本文件的 jump2kernel()。
 * BSP 层仅提供 jump2kernel() 和 boot_info。
 */
