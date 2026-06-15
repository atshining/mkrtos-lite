/*
 * mpu.c
 *
 *  Created on: ATShining
 *      Author: Administrator
 */
#include <types.h>
#include <asm/mpu.h>
#include <asm/sys.h>
#include <asm/mpu_armv7.h>
#include <thread.h>
#include <task.h>
#if CONFIG_MPU
static volatile umword_t *MPUCR = (umword_t *)0xE000ED94;

void mpu_init(void)
{
    mpu_enable();
}
void mpu_disable(void)
{
    ARM_MPU_Disable();
}
void mpu_enable(void)
{
    ARM_MPU_Enable(4);
}
void mpu_calc_regs(region_info_t *region, umword_t addr, umword_t size, uint8_t attrs, uint8_t region_inx, uint8_t regions_bits)
{
    region->rbar = ARM_MPU_RBAR(region_inx, addr);
    region->rasr = ARM_MPU_RASR(0, attrs, 0UL, 0UL,
                                1UL, 1UL, regions_bits, ffs(size) - 1);
}
void mpu_region_set(int inx, umword_t rbar, umword_t rasr)
{
    mpu_disable();
    ARM_MPU_SetRegionEx(inx, rbar, rasr);
    mpu_enable();
}
void mpu_region_clr(int inx)
{
    /*
     * 先禁用 MPU 再清除 region，避免 MPU 使能状态下
     * 写 RBAR=0 时短暂产生基址为 0 的 rogue region。
     */
    mpu_disable();
    ARM_MPU_ClrRegion(inx);
    mpu_enable();
}

void mpu_region_set_batch(const region_info_t *regions, uint8_t count)
{
    uint8_t i;

    mpu_disable();
    for (i = 0; i < count; i++)
    {
        int inx = (int)regions[i].slot;
        if (inx >= 0 && inx < CONFIG_REGION_NUM)
        {
            ARM_MPU_SetRegionEx(inx, regions[i].rbar, regions[i].rasr);
        }
    }
    mpu_enable();
}
void mpu_switch_to_task(struct task *tk)
{
    task_mem_t *tk_mem;

    if (!tk)
    {
        return;
    }

    tk_mem = &tk->mem;
    mpu_disable();
    for (int i = 0; i < CONFIG_REGION_NUM; i++)
    {
        region_info_t *ri = &tk_mem->pt_regions[i];

        /*
         * 检查位图判断此 region slot 是否被分配。
         * 已分配: 加载 rbar/rasr 到硬件。
         * 未分配: 清除硬件 region。
         */
        if (MK_GET_BIT(tk_mem->pt_regions_bit_map[0], i))
        {
            ARM_MPU_SetRegionEx(i, ri->rbar, ri->rasr);
        }
        else
        {
            ARM_MPU_ClrRegion(i);
        }
    }
    mpu_enable();
}
void mpu_switch_to(void)
{
    struct task *tk = task_get_current();

    mpu_switch_to_task(tk);
}
#else
void mpu_switch_to(void)
{
}
void mpu_switch_to_task(struct task *tk)
{
}
#endif
