#pragma once
#include <task.h>

#if CONFIG_MPU
#if CONFIG_MPU_VERSION == 2
#define MPU_ALIGN_SIZE 32
#endif

void mpu_init(void);
void mpu_disable(void);
void mpu_enable(void);
void mpu_region_set(int inx, umword_t rbar, umword_t rasr);
void mpu_region_clr(int inx);

/**
 * @brief 批量配置多个 MPU region
 *
 * 一次性禁用 MPU → 逐 region 配置 → 重新使能，避免
 * mpu_region_set 逐次调用产生的 2N 次 MPU 开关开销。
 *
 * @param regions   {region_index, rbar, rasr} 三元组数组
 * @param count     region 数量
 */
void mpu_region_set_batch(const region_info_t *regions, uint8_t count);
void mpu_calc_regs(region_info_t *region, umword_t addr, umword_t size, uint8_t attrs, uint8_t region_inx, uint8_t regions_bits);
void mpu_switch_to(void);
void mpu_switch_to_task(struct task *tk);
static inline umword_t vpage_attrs_to_page_attrs(enum vpage_prot_attrs attrs)
{
    umword_t to_attrs = 0;

    if (attrs & VPAGE_PROT_RO)
    {
        to_attrs = REGION_RO;
    }
    if ((attrs & VPAGE_PROT_RW) == VPAGE_PROT_RW)
    {
        to_attrs = REGION_RWX;
    }
    if ((attrs & VPAGE_PROT_RWX) == VPAGE_PROT_RWX)
    {
        to_attrs = REGION_RWX;
    }
    return to_attrs;
}
#else
#if !IS_ENABLED(CONFIG_MMU)
static inline void mpu_init(void)
{
}
static inline void mpu_disable(void)
{
}
static inline void mpu_enable(void)
{
}
static inline void mpu_calc_regs(region_info_t *region, umword_t addr, umword_t size, uint8_t attrs, uint8_t region_inx, uint8_t regions_bits)
{
}
static inline void mpu_region_set(int inx, umword_t rbar, umword_t rasr)
{
}

static inline void mpu_region_clr(int inx)
{
}
void mpu_switch_to(void);
void mpu_switch_to_task(struct task *tk);
static inline umword_t vpage_attrs_to_page_attrs(enum vpage_prot_attrs attrs)
{
    return 0xff;
}
#else
static inline void mpu_switch_to_task(struct task *tk)
{
}
#endif
#endif
