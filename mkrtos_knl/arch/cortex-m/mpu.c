/*
 * mpu.c
 *
 *  Created on: ATShining
 *      Author: Administrator
 *
 * 同时支持 ARMv7-M (Cortex-M3/M4/M7) 与 ARMv8-M (Cortex-M33) MPU，
 * 由 CONFIG_MPU_VERSION 选择：
 *   1 = ARMv7-M : RBAR/RASR，2 的幂次 size + SRD 子区域（mpu_armv7.h）
 *   2 = ARMv8-M : RBAR/RLAR base/limit + MAIR 属性索引（mpu_armv8.h）
 */
#include <types.h>
#include <asm/mpu.h>
#include <asm/sys.h>
#include <thread.h>
#include <task.h>

#if CONFIG_MPU_VERSION >= 2
/* ARMv8-M：mpu_armv8.h 已由 asm/sys.h 引入（core_cm33.h 提供 MPU_Type/RLAR 等） */
#else
#include <asm/mpu_armv7.h>
#endif

#if CONFIG_MPU

/* ================================================================
 * ARMv8-M (Cortex-M33) 实现
 * ================================================================ */
#if CONFIG_MPU_VERSION >= 2

/* MAIR 属性索引 */
#define MPU_MAIR_IDX_NORMAL   0U   /* Normal, write-back, read/write-allocate */
#define MPU_MAIR_IDX_DEVICE   1U   /* Device-nGnRnE（外设，暂未使用） */

/*
 * 把 mkrtos 的 region_rights 映射为 ARMv8-M RBAR 的 (RO, NP, XN)。
 *   REGION_PRIV(1): 仅特权可读写，XN=0        → RO=0 NP=0
 *   REGION_RO  (2): 任意权限只读、可执行(代码) → RO=1 NP=1
 *   REGION_RWX (3): 任意权限读写、可执行        → RO=0 NP=1
 */
static inline umword_t mpu_v8_make_rbar(umword_t base, uint8_t attrs)
{
    uint32_t ro, np, xn;

    switch (attrs)
    {
    case REGION_PRIV:
        ro = 0U; np = 0U; xn = 0U;
        break;
    case REGION_RO:
        ro = 1U; np = 1U; xn = 0U;
        break;
    case REGION_RWX:
    default:
        ro = 0U; np = 1U; xn = 0U;
        break;
    }
    return ARM_MPU_RBAR(base, ARM_MPU_SH_NON, ro, np, xn);
}

void mpu_init(void)
{
    /* MAIR0[idx0] = Normal memory, outer/inner write-back, read+write allocate */
    ARM_MPU_SetMemAttr(MPU_MAIR_IDX_NORMAL,
                       ARM_MPU_ATTR(ARM_MPU_ATTR_MEMORY_(1, 1, 1, 1),
                                    ARM_MPU_ATTR_MEMORY_(1, 1, 1, 1)));
    /* MAIR0[idx1] = Device-nGnRnE（备用） */
    ARM_MPU_SetMemAttr(MPU_MAIR_IDX_DEVICE,
                       ARM_MPU_ATTR(ARM_MPU_ATTR_DEVICE, ARM_MPU_ATTR_DEVICE_nGnRnE));
    mpu_enable();
}

void mpu_disable(void)
{
    ARM_MPU_Disable();
}

void mpu_enable(void)
{
    /* PRIVDEFENA(bit2)：未被 region 覆盖处特权态使用默认背景映射 */
    ARM_MPU_Enable(MPU_CTRL_PRIVDEFENA_Msk);
}

void mpu_calc_regs(mk_region_info_t *region, umword_t addr, umword_t size,
                   uint8_t attrs, uint8_t region_inx, uint8_t regions_bits)
{
    umword_t limit = addr + size - 1U; /* 含末字节；RLAR 取 [31:5] */

    (void)region_inx;   /* v8 由 RNR 单独选择 region */
    (void)regions_bits; /* v8 无 SRD */

    region->rbar = mpu_v8_make_rbar(addr, attrs);
    region->rlar = ARM_MPU_RLAR(limit, MPU_MAIR_IDX_NORMAL);
}

void mpu_region_set(int inx, umword_t rbar, umword_t rlar)
{
    mpu_disable();
    ARM_MPU_SetRegion((uint32_t)inx, rbar, rlar);
    mpu_enable();
}

void mpu_region_clr(int inx)
{
    uint32_t ctrl = MPU->CTRL;
    int was_enabled = (ctrl & MPU_CTRL_ENABLE_Msk);

    if (was_enabled)
    {
        mpu_disable();
    }
    ARM_MPU_ClrRegion((uint32_t)inx);
    if (was_enabled)
    {
        mpu_enable();
    }
}

void mpu_region_set_batch(const mk_region_info_t *regions, uint8_t count)
{
    uint8_t i;
    uint32_t ctrl = MPU->CTRL;
    int was_enabled = (ctrl & MPU_CTRL_ENABLE_Msk);

    if (was_enabled)
    {
        mpu_disable();
    }
    for (i = 0; i < count; i++)
    {
        int inx = (int)regions[i].slot;
        if (inx >= 0 && inx < CONFIG_REGION_NUM)
        {
            ARM_MPU_SetRegion((uint32_t)inx, regions[i].rbar, regions[i].rlar);
        }
    }
    if (was_enabled)
    {
        mpu_enable();
    }
}

void mpu_switch_to_task(struct mk_task *tk)
{
    mk_task_mem_t *tk_mem;

    if (!tk)
    {
        return;
    }

    tk_mem = &tk->mem;
    mpu_disable();
    for (int i = 0; i < CONFIG_REGION_NUM; i++)
    {
        mk_region_info_t *ri = &tk_mem->pt_regions[i];

        if (MK_GET_BIT(tk_mem->pt_regions_bit_map[0], i))
        {
            ARM_MPU_SetRegion((uint32_t)i, ri->rbar, ri->rlar);
        }
        else
        {
            ARM_MPU_ClrRegion((uint32_t)i);
        }
    }
    mpu_enable();
}

void mpu_switch_to(void)
{
    struct mk_task *tk = mk_task_get_current();

    mpu_switch_to_task(tk);
}

/* ================================================================
 * ARMv7-M (Cortex-M3/M4/M7) 实现（原实现，保持不变）
 * ================================================================ */
#else /* CONFIG_MPU_VERSION < 2 */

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
void mpu_calc_regs(mk_region_info_t *region, umword_t addr, umword_t size, uint8_t attrs, uint8_t region_inx, uint8_t regions_bits)
{
    uint8_t ap = attrs & 0x0FU;  /* 低 4 位 = AP */

    region->rbar = ARM_MPU_RBAR(region_inx, addr);

    if (attrs & REGION_DEVICE) {
        /*
         * 设备内存: 不缓存、不缓冲、不可共享 → TEX=2, C=0, B=0, S=0
         */
        region->rasr = ARM_MPU_RASR(0, ap, 2UL, 0UL, 0UL, 0UL,
                                    regions_bits, ffs(size) - 1);
    } else {
        /*
         * 普通可缓存内存: Write-Back, Write-Allocate → TEX=0, C=1, B=1, S=0
         */
        region->rasr = ARM_MPU_RASR(0, ap, 0UL, 0UL, 1UL, 1UL,
                                    regions_bits, ffs(size) - 1);
    }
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
     * 保存 MPU 使能状态再清除 region。
     * 在沙箱（MPU 已禁用）中调用时不能盲目 mpu_enable()，
     * 否则会意外激活沙箱中残留的 region 配置。
     */
    uint32_t ctrl = MPU->CTRL;
    int was_enabled = (ctrl & 1);

    if (was_enabled)
    {
        mpu_disable();
    }
    ARM_MPU_ClrRegion(inx);
    if (was_enabled)
    {
        mpu_enable();
    }
}

void mpu_region_set_batch(const mk_region_info_t *regions, uint8_t count)
{
    uint8_t i;
    uint32_t ctrl = MPU->CTRL;
    int was_enabled = (ctrl & 1);

    if (was_enabled)
    {
        mpu_disable();
    }
    for (i = 0; i < count; i++)
    {
        int inx = (int)regions[i].slot;
        if (inx >= 0 && inx < CONFIG_REGION_NUM)
        {
            ARM_MPU_SetRegionEx(inx, regions[i].rbar, regions[i].rasr);
        }
    }
    if (was_enabled)
    {
        mpu_enable();
    }
}
void mpu_switch_to_task(struct mk_task *tk)
{
    mk_task_mem_t *tk_mem;

    if (!tk)
    {
        return;
    }

    tk_mem = &tk->mem;
    mpu_disable();
    for (int i = 0; i < CONFIG_REGION_NUM; i++)
    {
        mk_region_info_t *ri = &tk_mem->pt_regions[i];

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
    struct mk_task *tk = mk_task_get_current();

    mpu_switch_to_task(tk);
}

#endif /* CONFIG_MPU_VERSION */

#else /* !CONFIG_MPU */
void mpu_switch_to(void)
{
}
void mpu_switch_to_task(struct mk_task *tk)
{
}
#endif
