/*
 * arch_irq.c — STM32F2xx NVIC 中断优先级设置 (board-specific)
 */
#include <types.h>
#include <arch.h>
#include <asm/sys.h>

void mk_arch_set_enable_irq_prio(int inx, int sub_prio, int pre_prio)
{
    NVIC_InitTypeDef NVIC_InitStructure;
    NVIC_InitStructure.NVIC_IRQChannel = inx;
    NVIC_InitStructure.NVIC_IRQChannelPreemptionPriority = pre_prio;
    NVIC_InitStructure.NVIC_IRQChannelSubPriority = sub_prio;
    NVIC_InitStructure.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&NVIC_InitStructure);
}

void mk_sys_reset(void)
{
    __set_FAULTMASK(1); // 关闭所有中端
    NVIC_SystemReset(); // 复位
}
