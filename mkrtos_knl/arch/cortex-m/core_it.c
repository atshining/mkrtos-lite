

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
    mk_printk("\n=== NMI ===\n");
    mk_printk("  Task: %s\n", mk_task_get_current_name());
    while (1)
        ;
}

/**
 * @brief  This function handles Memory Manage exception.
 * @param  None
 * @retval None
 */
void MemManage_Handler(void)
{
    uint32_t cfsr = SCB->CFSR;
    uint32_t mmfar = SCB->MMFAR;
    uint32_t lr_val = cmb_get_lr();

    /*
     * 清除 MemManage 故障标志（写 1 清零）。
     * CFSR 的 MemManage 部分: bits [7:0]。
     */
    SCB->CFSR |= (cfsr & 0xFF);

    mk_printk("\n=== MPU MemManage Fault ===\n");
    mk_printk("  MMFAR (fault addr): 0x%lx\n", (unsigned long)mmfar);
    mk_printk("  CFSR: 0x%lx\n", (unsigned long)cfsr);

    if (cfsr & (1 << 0))
    {
        mk_printk("  IACCVIOL: instruction access violation\n");
    }
    if (cfsr & (1 << 1))
    {
        mk_printk("  DACCVIOL: data access violation\n");
    }
    if (cfsr & (1 << 3))
    {
        mk_printk("  MUNSTKERR: unstack error\n");
    }
    if (cfsr & (1 << 4))
    {
        mk_printk("  MSTKERR: stack error\n");
    }
    if (cfsr & (1 << 7))
    {
        mk_printk("  MMARVALID: MMFAR valid\n");
    }

    mk_printk("  Task: %s\n", mk_task_get_current_name());
    mk_printk("===============================\n");

    /* Full CmBacktrace dump: registers, call stack, fault diagnosis */
    mkrtos_fault_handler_finish(lr_val);
}

/**
 * @brief  This function handles Bus Fault exception.
 * @param  None
 * @retval None
 */
void BusFault_Handler(void)
{
    uint32_t lr_val = cmb_get_lr();
    uint32_t cfsr = SCB->CFSR;

    mk_printk("\n=== BusFault ===\n");
    mk_printk("  CFSR: 0x%lx\n", (unsigned long)cfsr);

    if (cfsr & (1 << 8))
    {
        mk_printk("  IBUSERR: instruction bus error\n");
    }
    if (cfsr & (1 << 9))
    {
        mk_printk("  PRECISERR: precise data bus error, BFAR: 0x%lx\n",
               (unsigned long)SCB->BFAR);
    }
    if (cfsr & (1 << 10))
    {
        mk_printk("  IMPREISERR: imprecise data bus error\n");
    }
    if (cfsr & (1 << 11))
    {
        mk_printk("  UNSTKERR: unstack error\n");
    }
    if (cfsr & (1 << 12))
    {
        mk_printk("  STKERR: stack error\n");
    }
    if (cfsr & (1 << 15))
    {
        mk_printk("  BFARVALID: BFAR valid\n");
    }

    mk_printk("  Task: %s\n", mk_task_get_current_name());
    mk_printk("===============================\n");

    /* Clear BusFault flags (bits [15:8]) — write 1 to clear */
    SCB->CFSR |= (cfsr & 0xFF00);

    mkrtos_fault_handler_finish(lr_val);
}

/**
 * @brief  This function handles Usage Fault exception.
 * @param  None
 * @retval None
 */
void UsageFault_Handler(void)
{
    uint32_t lr_val = cmb_get_lr();
    uint32_t cfsr = SCB->CFSR;

    mk_printk("\n=== UsageFault ===\n");
    mk_printk("  CFSR: 0x%lx\n", (unsigned long)cfsr);

    if (cfsr & (1 << 16))
    {
        mk_printk("  UNDEFINSTR: undefined instruction\n");
    }
    if (cfsr & (1 << 17))
    {
        mk_printk("  INVSTATE: invalid state\n");
    }
    if (cfsr & (1 << 18))
    {
        mk_printk("  INVPC: invalid PC load\n");
    }
    if (cfsr & (1 << 19))
    {
        mk_printk("  NOCP: no coprocessor\n");
    }
    if (cfsr & (1 << 24))
    {
        mk_printk("  UNALIGNED: unaligned access\n");
    }
    if (cfsr & (1 << 25))
    {
        mk_printk("  DIVBYZERO: divide by zero\n");
    }

    mk_printk("  Task: %s\n", mk_task_get_current_name());
    mk_printk("===============================\n");

    /* Clear UsageFault flags (bits [25:16]) — write 1 to clear */
    SCB->CFSR |= (cfsr & 0xFFFF0000);

    mkrtos_fault_handler_finish(lr_val);
}

/**
 * @brief  This function handles Debug Monitor exception.
 * @param  None
 * @retval None
 */
void DebugMon_Handler(void)
{
    uint32_t lr_val = cmb_get_lr();

    mk_printk("\n=== DebugMon ===\n");
    mk_printk("  Task: %s\n", mk_task_get_current_name());

    mkrtos_fault_handler_finish(lr_val);
}
