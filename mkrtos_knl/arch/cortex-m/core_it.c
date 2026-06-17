

#include <cm_backtrace.h>
#include <asm/sys.h>
#include <task.h>
#include <printk.h>
/**
 * @brief   This function handles NMI exception.
 * @param  None
 * @retval None
 */
void NMI_Handler(void)
{
  // printk("%s\n", __FUNCTION__);
  while (1)
    ;
}

/**
 * @brief  This function handles Hard Fault exception.
 * @param  None
 * @retval None
 */
// void HardFault_Handler(void)
// {
//   uint32_t lr_val = cmb_get_lr();
//   bool_t is_knl = is_run_knl();
//   bool_t reset_r9 = FALSE;

//   printk("%s\n", __FUNCTION__);
//   // cm_backtrace_fault(lr_val, cmb_get_msp() + sizeof(uint32_t) * 9);
//   // reset_r9 = task_knl_kill(thread_get_current(), is_knl);
//   // if (reset_r9)
//   // {
//   //   do
//   //   {
//   //     __asm__ __volatile__(
//   //         "mov r9, %0\n\t"
//   //         :                                                   /* 无输出操作数 */
//   //         : "r"(task_get_current()->mm_space->mm_block) // 输入操作数，将value的值传递给R0寄存器
//   //         :                                                   // 告诉编译器R9寄存器将被修改
//   //     );
//   //   } while (0);
//   // }
//   while (1)
//     ;
// }

/**
 * @brief  This function handles Memory Manage exception.
 * @param  None
 * @retval None
 */
void MemManage_Handler(void)
{
    uint32_t cfsr = SCB->CFSR;
    uint32_t mmfar = SCB->MMFAR;

    /*
     * 清除 MemManage 故障标志（写 1 清零）。
     * CFSR 的 MemManage 部分: bits [7:0]。
     */
    SCB->CFSR |= (cfsr & 0xFF);

    printk("\n=== MPU MemManage Fault ===\n");
    printk("  MMFAR (fault addr): 0x%lx\n", (unsigned long)mmfar);
    printk("  CFSR: 0x%lx\n", (unsigned long)cfsr);

    if (cfsr & (1 << 0))
    {
        printk("  IACCVIOL: instruction access violation\n");
    }
    if (cfsr & (1 << 1))
    {
        printk("  DACCVIOL: data access violation\n");
    }
    if (cfsr & (1 << 3))
    {
        printk("  MUNSTKERR: unstack error\n");
    }
    if (cfsr & (1 << 4))
    {
        printk("  MSTKERR: stack error\n");
    }
    if (cfsr & (1 << 7))
    {
        printk("  MMARVALID: MMFAR valid\n");
    }

    printk("  Task: %s\n", task_get_current_name());
    printk("===============================\n");

    /* 进入死循环（后续可扩展为终止当前任务并调度下一个） */
    while (1)
        ;
}

/**
 * @brief  This function handles Bus Fault exception.
 * @param  None
 * @retval None
 */
void BusFault_Handler(void)
{
  while (1)
    ;
  // uint32_t lr_val = cmb_get_lr();
  // bool_t is_knl = is_run_knl();

  // bool_t reset_r9 = FALSE;

  // printk("%s\n", __FUNCTION__);
  // cm_backtrace_fault(lr_val, cmb_get_psp() + sizeof(uint32_t) * 9);
  // reset_r9 = task_knl_kill(thread_get_current(), is_knl);
  // if (reset_r9)
  // {
  //   do
  //   {
  //     __asm__ __volatile__(
  //         "mov r9, %0\n\t"
  //         :                                                   /* 无输出操作数 */
  //         : "r"(task_get_current()->mm_space->mm_block) // 输入操作数，将value的值传递给R0寄存器
  //         :                                                   // 告诉编译器R9寄存器将被修改
  //     );
  //   } while (0);
  // }
}

/**
 * @brief  This function handles Usage Fault exception.
 * @param  None
 * @retval None
 */
void UsageFault_Handler(void)
{
  while (1)
    ;
  // uint32_t lr_val = cmb_get_lr();
  // bool_t is_knl = is_run_knl();
  // printk("%s\n", __FUNCTION__);
  // if (SCB->CFSR & (1 << 16))
  // {
  //   printk("Undefined instruction error\n");
  // }
  // if (SCB->CFSR & (1 << 17))
  // {
  //   printk("Trying to switch to the wrong state\n");
  // }
  // if (SCB->CFSR & (1 << 18))
  // {
  //   printk("An exception attempting to execute an EXC_RETURN error\n");
  // }
  // if (SCB->CFSR & (1 << 19))
  // {
  //   printk("An attempt was made to execute a coprocessor instruction\n");
  // }
  // if (SCB->CFSR & (1 << 24))
  // {
  //   printk("A non-access error was generated\n");
  // }
  // if (SCB->CFSR & (1 << 25))
  // {
  //   printk("Division by zero error\n");
  // }
  // bool_t reset_r9 = FALSE;

  // printk("%s\n", __FUNCTION__);
  // cm_backtrace_fault(lr_val, cmb_get_psp() + sizeof(uint32_t) * 9);
  // reset_r9 = task_knl_kill(thread_get_current(), is_knl);
  // if (reset_r9)
  // {
  //   do
  //   {
  //     __asm__ __volatile__(
  //         "mov r9, %0\n\t"
  //         :                                                   /* 无输出操作数 */
  //         : "r"(task_get_current()->mm_space->mm_block) // 输入操作数，将value的值传递给R0寄存器
  //         :                                                   // 告诉编译器R9寄存器将被修改
  //     );
  //   } while (0);
  // }
}

/**
 * @brief  This function handles Debug Monitor exception.
 * @param  None
 * @retval None
 */
void DebugMon_Handler(void)
{
  while (1)
    ;
  // printk("%s\n", __FUNCTION__);
}
