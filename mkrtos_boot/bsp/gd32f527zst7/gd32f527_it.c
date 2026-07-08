/*!
    \file    gd32f527_it.c
    \brief   interrupt service routines (mkrtos boot copy)

    源自 GD32F527 固件库 Template/gd32f527_it.c。
    去除了 main.h / systick.h 依赖。
*/

#include "gd32f527_it.h"

#define MULTI_ECC_ERROR_HANDLE(s) do{}while(1)
#define SINGLE_ECC_ERROR_HANDLE(s) do{}while(1)

void NMI_Handler(void)
{
    if ((SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCME0)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCME1)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCME2)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCME3)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCME4)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCME5)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCME6))) {
        MULTI_ECC_ERROR_HANDLE("SRAM or FLASH multi-bits non-correction ECC error\r\n");
    } else {
        while (1) { }
    }
}

void SYSCFG_SINGLE_BIT_ECC_ER_IRQHandler(void)
{
    if ((SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCSE0)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCSE1)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCSE2)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCSE3)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCSE4)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCSE5)) ||
        (SET == syscfg_interrupt_flag_get(SYSCFG_INT_FLAG_ECCSE6))) {
        SINGLE_ECC_ERROR_HANDLE("SRAM or FLASH single bit ECC error\r\n");
    }
}

void FPU_IRQHandler(void)          { while (1) { } }
void HardFault_Handler(void)       { while (1) { } }
void MemManage_Handler(void)       { while (1) { } }
void BusFault_Handler(void)        { while (1) { } }
void UsageFault_Handler(void)      { while (1) { } }
void SVC_Handler(void)             { }
void DebugMon_Handler(void)        { }
void PendSV_Handler(void)          { }
void SysTick_Handler(void)         { }
