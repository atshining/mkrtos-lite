/*!
    \file    gd32f527_it.h
    \brief   the header file of the ISR (mkrtos boot copy)

    源自 GD32F527 固件库 Template/gd32f527_it.h。
*/

#ifndef GD32F527_IT_H
#define GD32F527_IT_H

#include "gd32f527.h"

void NMI_Handler(void);
void SYSCFG_SINGLE_BIT_ECC_ER_IRQHandler(void);
void FPU_IRQHandler(void);
void HardFault_Handler(void);
void MemManage_Handler(void);
void BusFault_Handler(void);
void UsageFault_Handler(void);
void SVC_Handler(void);
void DebugMon_Handler(void);
void PendSV_Handler(void);
void SysTick_Handler(void);

#endif /* GD32F527_IT_H */
