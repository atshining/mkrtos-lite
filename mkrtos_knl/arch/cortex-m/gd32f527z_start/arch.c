/*
 * arch_irq.c — GD32F5xx NVIC 中断优先级设置 (board-specific)
 */
#include <types.h>
#include <arch.h>
#include <gd32f527.h>

void mk_arch_set_enable_irq_prio(int inx, int sub_prio, int pre_prio)
{
    /* GD32 标准外设库用 nvic_irq_enable(irq, pre, sub) */
    nvic_irq_enable((uint8_t)inx, (uint8_t)pre_prio, (uint8_t)sub_prio);
}

void mk_sys_reset(void)
{
    __set_FAULTMASK(1); // 关闭所有中端
    NVIC_SystemReset(); // 复位
}
