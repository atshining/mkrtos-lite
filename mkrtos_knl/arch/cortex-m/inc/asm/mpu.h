#pragma once
#include <task.h>

/*
 * 硬件栈溢出检测 (PSPLIM)
 *
 * Cortex-M4/M7 提供 PSPLIM 寄存器，硬件在线程模式使用 PSP 时自动检测
 * PSP < PSPLIM → UsageFault (STKOF)。相比软件金丝雀模式，硬件检测是零开销的。
 *
 * 此功能通过 CONFIG_HW_STACK_GUARD 启用。若硬件不支持 (Cortex-M3)，
 * 访问 PSPLIM 会触发 UsageFault，因此默认禁用。
 */
#if IS_ENABLED(CONFIG_HW_STACK_GUARD)

/**
 * @brief 为当前线程设置 PSP 栈底边界
 *
 * 写入 PSPLIM 寄存器，硬件在 PSP < PSPLIM 时立即触发 UsageFault。
 * @param stack_bottom 用户栈的最低有效地址
 */
static inline void psplim_set(uint32_t stack_bottom)
{
    __asm__ volatile("MSR PSPLIM, %0" :: "r"(stack_bottom));
}

/**
 * @brief 清除 PSPLIM（内核线程切换时调用）
 */
static inline void psplim_clear(void)
{
    __asm__ volatile("MSR PSPLIM, %0" :: "r"(0));
}

#else

static inline void psplim_set(uint32_t stack_bottom) { (void)stack_bottom; }
static inline void psplim_clear(void) {}

#endif /* CONFIG_HW_STACK_GUARD */

#if CONFIG_MPU
#define MPU_ALIGN_SIZE 32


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
void mpu_region_set_batch(const mk_region_info_t *regions, uint8_t count);
void mpu_calc_regs(mk_region_info_t *region, umword_t addr, umword_t size, uint8_t attrs, uint8_t region_inx, uint8_t regions_bits);
void mpu_switch_to(void);
void mpu_switch_to_task(struct mk_task *tk);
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
static inline void mpu_calc_regs(mk_region_info_t *region, umword_t addr, umword_t size, uint8_t attrs, uint8_t region_inx, uint8_t regions_bits)
{
}
static inline void mpu_region_set(int inx, umword_t rbar, umword_t rasr)
{
}

static inline void mpu_region_clr(int inx)
{
}
void mpu_switch_to(void);
void mpu_switch_to_task(struct mk_task *tk);
static inline umword_t vpage_attrs_to_page_attrs(enum vpage_prot_attrs attrs)
{
    return 0xff;
}
#else
static inline void mpu_switch_to_task(struct mk_task *tk)
{
}
#endif
#endif
