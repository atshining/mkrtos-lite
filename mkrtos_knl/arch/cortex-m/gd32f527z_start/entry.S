.syntax unified
.thumb

.global  g_pfnVectors
.global  Default_Handler

/* start address for the initialization values of the .data section.
defined in linker script */
.word  _sidata
/* start address for the .data section. defined in linker script */
.word  _sdata
/* end address for the .data section. defined in linker script */
.word  _edata
/* start address for the .bss section. defined in linker script */
.word  _sbss
/* end address for the .bss section. defined in linker script */
.word  _ebss

.section  .text.Reset_Handler
.weak  Reset_Handler
.type  Reset_Handler, %function
Reset_Handler:

  mov r7, r0
/* Copy the data segment initializers from flash to SRAM */
  movs  r1, #0
  b  LoopCopyDataInit

CopyDataInit:
  ldr  r3, =_sidata
  ldr  r3, [r3, r1]
  str  r3, [r0, r1]
  adds  r1, r1, #4

LoopCopyDataInit:
  ldr  r0, =_sdata
  ldr  r3, =_edata
  adds  r2, r0, r1
  cmp  r2, r3
  bcc  CopyDataInit
  ldr  r2, =_sbss
  b  LoopFillZerobss
/* Zero fill the bss segment. */
FillZerobss:
  movs  r3, #0
  str  r3, [r2], #4

LoopFillZerobss:
  ldr  r3, = _ebss
  cmp  r2, r3
  bcc  FillZerobss

/* Set sp */
  ldr r0, = _estack
  ldr r0, [r0]
  msr msp, r0

/*set boot info. */
  mov r0, r7
/* Call the application's entry point.*/
  bl  start_kernel
  bx  lr
.size  Reset_Handler, .-Reset_Handler

/**
 * @brief  Default handler — infinite loop, preserving state for the debugger.
 */
    .section  .text.Default_Handler,"ax",%progbits
Default_Handler:
Infinite_Loop:
  b  Infinite_Loop
  .size  Default_Handler, .-Default_Handler

/******************************************************************************
*
* GD32F527 (Cortex-M33) 中断向量表。
* 16 个内核异常 + 103 个外部中断（全部路由到内核通用分发器 entry_handler，
* 由 IPSR 读取具体 IRQ 号，与 netduino2 同一模型）。
*
*******************************************************************************/
  .section  .isr_vector,"a",%progbits
  .type  g_pfnVectors, %object
  .size  g_pfnVectors, .-g_pfnVectors

g_pfnVectors:
  .word  _estack
  .word  Reset_Handler
  .word  NMI_Handler
  .word  HardFault_Handler
  .word  MemManage_Handler
  .word  BusFault_Handler
  .word  UsageFault_Handler
  .word  0
  .word  0
  .word  0
  .word  0
  .word  SVC_Handler
  .word  DebugMon_Handler
  .word  0
  .word  PendSV_Handler
  .word  SysTick_Handler

  /* External Interrupts (GD32F527: 103 个, vector 16 ~ 118) */
  .word  entry_handler   /* 0   WWDGT              */
  .word  entry_handler   /* 1   LVD/EXTI16         */
  .word  entry_handler   /* 2   TAMPER_STAMP       */
  .word  entry_handler   /* 3   RTC_WKUP           */
  .word  entry_handler   /* 4   FMC                */
  .word  entry_handler   /* 5   RCU_CTC            */
  .word  entry_handler   /* 6   EXTI0              */
  .word  entry_handler   /* 7   EXTI1              */
  .word  entry_handler   /* 8   EXTI2              */
  .word  entry_handler   /* 9   EXTI3              */
  .word  entry_handler   /* 10  EXTI4              */
  .word  entry_handler   /* 11  DMA0_Channel0      */
  .word  entry_handler   /* 12  DMA0_Channel1      */
  .word  entry_handler   /* 13  DMA0_Channel2      */
  .word  entry_handler   /* 14  DMA0_Channel3      */
  .word  entry_handler   /* 15  DMA0_Channel4      */
  .word  entry_handler   /* 16  DMA0_Channel5      */
  .word  entry_handler   /* 17  DMA0_Channel6      */
  .word  entry_handler   /* 18  ADC                */
  .word  entry_handler   /* 19  CAN0_TX            */
  .word  entry_handler   /* 20  CAN0_RX0           */
  .word  entry_handler   /* 21  CAN0_RX1           */
  .word  entry_handler   /* 22  CAN0_EWMC          */
  .word  entry_handler   /* 23  EXTI5_9            */
  .word  entry_handler   /* 24  TIMER0_BRK_TIMER8  */
  .word  entry_handler   /* 25  TIMER0_UP_TIMER9   */
  .word  entry_handler   /* 26  TIMER0_TRG_CMT_T10 */
  .word  entry_handler   /* 27  TIMER0_Channel     */
  .word  entry_handler   /* 28  TIMER1             */
  .word  entry_handler   /* 29  TIMER2             */
  .word  entry_handler   /* 30  TIMER3             */
  .word  entry_handler   /* 31  I2C0_EV            */
  .word  entry_handler   /* 32  I2C0_ER            */
  .word  entry_handler   /* 33  I2C1_EV            */
  .word  entry_handler   /* 34  I2C1_ER            */
  .word  entry_handler   /* 35  SPI0               */
  .word  entry_handler   /* 36  SPI1               */
  .word  entry_handler   /* 37  USART0             */
  .word  entry_handler   /* 38  USART1             */
  .word  entry_handler   /* 39  USART2             */
  .word  entry_handler   /* 40  EXTI10_15          */
  .word  entry_handler   /* 41  RTC_Alarm          */
  .word  entry_handler   /* 42  USBFS_WKUP         */
  .word  entry_handler   /* 43  TIMER7_BRK_TIMER11 */
  .word  entry_handler   /* 44  TIMER7_UP_TIMER12  */
  .word  entry_handler   /* 45  TIMER7_TRG_CMT_T13 */
  .word  entry_handler   /* 46  TIMER7_Channel     */
  .word  entry_handler   /* 47  DMA0_Channel7      */
  .word  entry_handler   /* 48  EXMC               */
  .word  entry_handler   /* 49  SDIO               */
  .word  entry_handler   /* 50  TIMER4             */
  .word  entry_handler   /* 51  SPI2               */
  .word  entry_handler   /* 52  UART3              */
  .word  entry_handler   /* 53  UART4              */
  .word  entry_handler   /* 54  TIMER5_DAC         */
  .word  entry_handler   /* 55  TIMER6             */
  .word  entry_handler   /* 56  DMA1_Channel0      */
  .word  entry_handler   /* 57  DMA1_Channel1      */
  .word  entry_handler   /* 58  DMA1_Channel2      */
  .word  entry_handler   /* 59  DMA1_Channel3      */
  .word  entry_handler   /* 60  DMA1_Channel4      */
  .word  entry_handler   /* 61  ENET               */
  .word  entry_handler   /* 62  ENET_WKUP          */
  .word  entry_handler   /* 63  CAN1_TX            */
  .word  entry_handler   /* 64  CAN1_RX0           */
  .word  entry_handler   /* 65  CAN1_RX1           */
  .word  entry_handler   /* 66  CAN1_EWMC          */
  .word  entry_handler   /* 67  USBFS              */
  .word  entry_handler   /* 68  DMA1_Channel5      */
  .word  entry_handler   /* 69  DMA1_Channel6      */
  .word  entry_handler   /* 70  DMA1_Channel7      */
  .word  entry_handler   /* 71  USART5             */
  .word  entry_handler   /* 72  I2C2_EV            */
  .word  entry_handler   /* 73  I2C2_ER            */
  .word  entry_handler   /* 74  USBHS_EP1_Out      */
  .word  entry_handler   /* 75  USBHS_EP1_In       */
  .word  entry_handler   /* 76  USBHS_WKUP         */
  .word  entry_handler   /* 77  USBHS              */
  .word  entry_handler   /* 78  DCI                */
  .word  entry_handler   /* 79  CAU                */
  .word  entry_handler   /* 80  HAU_TRNG           */
  .word  entry_handler   /* 81  FPU                */
  .word  entry_handler   /* 82  UART6              */
  .word  entry_handler   /* 83  UART7              */
  .word  entry_handler   /* 84  SPI3               */
  .word  entry_handler   /* 85  SPI4               */
  .word  entry_handler   /* 86  SPI5               */
  .word  entry_handler   /* 87  SAI0               */
  .word  entry_handler   /* 88  TLI                */
  .word  entry_handler   /* 89  TLI_ER             */
  .word  entry_handler   /* 90  IPA                */
  .word  entry_handler   /* 91  DCI2 / reserved    */
  .word  entry_handler   /* 92  reserved           */
  .word  entry_handler   /* 93  reserved           */
  .word  entry_handler   /* 94  reserved           */
  .word  entry_handler   /* 95  reserved           */
  .word  entry_handler   /* 96  reserved           */
  .word  entry_handler   /* 97  I2C3_EV            */
  .word  entry_handler   /* 98  I2C3_ER            */
  .word  entry_handler   /* 99  I2C4_EV            */
  .word  entry_handler   /* 100 I2C4_ER            */
  .word  entry_handler   /* 101 I2C5_EV            */
  .word  entry_handler   /* 102 I2C5_ER            */
