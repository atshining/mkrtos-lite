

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
    printk("\n=== NMI ===\n");
    printk("  Task: %s\n", task_get_current_name());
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

    /* Full CmBacktrace dump: registers, call stack, fault diagnosis */
    mkrtos_panic(lr_val);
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

    printk("\n=== BusFault ===\n");
    printk("  CFSR: 0x%lx\n", (unsigned long)cfsr);

    if (cfsr & (1 << 8))
    {
        printk("  IBUSERR: instruction bus error\n");
    }
    if (cfsr & (1 << 9))
    {
        printk("  PRECISERR: precise data bus error, BFAR: 0x%lx\n",
               (unsigned long)SCB->BFAR);
    }
    if (cfsr & (1 << 10))
    {
        printk("  IMPREISERR: imprecise data bus error\n");
    }
    if (cfsr & (1 << 11))
    {
        printk("  UNSTKERR: unstack error\n");
    }
    if (cfsr & (1 << 12))
    {
        printk("  STKERR: stack error\n");
    }
    if (cfsr & (1 << 15))
    {
        printk("  BFARVALID: BFAR valid\n");
    }

    printk("  Task: %s\n", task_get_current_name());
    printk("===============================\n");

    /* Clear BusFault flags (bits [15:8]) — write 1 to clear */
    SCB->CFSR |= (cfsr & 0xFF00);

    mkrtos_panic(lr_val);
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

    printk("\n=== UsageFault ===\n");
    printk("  CFSR: 0x%lx\n", (unsigned long)cfsr);

    if (cfsr & (1 << 16))
    {
        printk("  UNDEFINSTR: undefined instruction\n");
    }
    if (cfsr & (1 << 17))
    {
        printk("  INVSTATE: invalid state\n");
    }
    if (cfsr & (1 << 18))
    {
        printk("  INVPC: invalid PC load\n");
    }
    if (cfsr & (1 << 19))
    {
        printk("  NOCP: no coprocessor\n");
    }
    if (cfsr & (1 << 24))
    {
        printk("  UNALIGNED: unaligned access\n");
    }
    if (cfsr & (1 << 25))
    {
        printk("  DIVBYZERO: divide by zero\n");
    }

    printk("  Task: %s\n", task_get_current_name());
    printk("===============================\n");

    /* Clear UsageFault flags (bits [25:16]) — write 1 to clear */
    SCB->CFSR |= (cfsr & 0xFFFF0000);

    mkrtos_panic(lr_val);
}

/**
 * @brief  This function handles Debug Monitor exception.
 * @param  None
 * @retval None
 */
void DebugMon_Handler(void)
{
    uint32_t lr_val = cmb_get_lr();

    printk("\n=== DebugMon ===\n");
    printk("  Task: %s\n", task_get_current_name());

    mkrtos_panic(lr_val);
}
