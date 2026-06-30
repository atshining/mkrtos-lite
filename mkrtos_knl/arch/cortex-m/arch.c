/**
 * @file arch.c
 * @author ATShining (1358745329@qq.com)
 * @brief
 * @version 0.1
 * @date 2023-09-25
 *
 * @copyright Copyright (c) 2023
 *
 */
#include <arch.h>
#include <types.h>
#include <util.h>
#include <auto_call.h>
#include <thread.h>
#include <task.h>
#include <printk.h>
#include <asm/sys.h>
#include <asm/mpu.h>
#include <boot_info.h>
#include <cm_backtrace.h>
#include <asm/thread_arch.h>
#include <asm/regs.h>

#define HARDWARE_VERSION "V1.0.0"
#define SOFTWARE_VERSION "V0.1.0"

__ALIGN__(8)
static uint8_t thread_knl_stack[THREAD_KNL_STACK_SIZE] = {0};
void *_sstack = thread_knl_stack;
void *_estack = thread_knl_stack + sizeof(thread_knl_stack);
static mk_boot_info_t boot_info; //!< 启动信息

void mk_sys_startup(void)
{
    /*
     * 关闭 STKALIGN (SCB->CCR bit 9)。
     * 启用时硬件会在异常入口对非 8 字节对齐的 SP 自动插入 4 字节 padding，
     * 导致 PendSV 保存的 knl_sp 比直接切换期望的多偏移 4 字节。
     * 直接切换恢复时不走异常返回，无法修正这个 padding，栈被逐步蚕食。
     * 现所有线程栈均已通过 mk_kmem_alloc_align(..., 8) 保证 8 字节对齐，
     * STKALIGN 已无必要。
     */
    #define SCB_CCR (*(volatile uint32_t *)0xE000ED14)
    SCB_CCR &= ~(1UL << 9);

    // 设置 systick 与 pendsv优先级为最低
    write_reg(REG0_ADDR, MASK_LSB(read_reg(REG0_ADDR), 16) | 0xffffUL);
    // 清空psp寄存器
    write_sysreg(0, psp);
    // 初始化systick时钟
    SysTick_Config(SystemCoreClock / CONFIG_SYS_SCHE_HZ);

    /*
     * DWT CYCCNT 必须在 mk_time_init_ns() 之前使能。
     * mk_time_init_ns() → time_sync_cyccnt_ref() 会读取 CYCCNT
     * 作为 64-bit 周期计数器的初始参考点。若 DWT 未使能，
     * 读取结果为 UNPREDICTABLE (ARMv7-M)，将导致
     * mk_time_now_ns() 在首次 SysTick ISR 前返回错误值。
     *
     * CoreSight 调试组件复位后可能处于锁定状态 (LAR)，
     * 必须先写入解锁密钥，否则 DWT 寄存器写入会被静默忽略，
     * CYCCNTENA 无法置位，周期计数器不计数。
     */
    (*(volatile uint32_t *)0xE0001FB0) = 0xC5ACCE55;       // DWT LAR unlock
    (*(volatile uint32_t *)0xE000EDFC) |= (1UL << 24);     // DEMCR.TRCENA
    (*(volatile uint32_t *)0xE0001004) = 0;                 // DWT_CYCCNT = 0
    (*(volatile uint32_t *)0xE0001000) |= 1;                // DWT_CTRL.CYCCNTENA

    /* 初始化高精度时间基准（依赖已使能的 DWT CYCCNT） */
    mk_time_init_ns();
}
void mk_sys_reset(void)
{
    __set_FAULTMASK(1); // 关闭所有中端
    NVIC_SystemReset(); // 复位
}
void mk_arch_disable_irq(int inx)
{
    NVIC_DisableIRQ(inx);
}
void mk_arch_enable_irq(int inx)
{
    NVIC_EnableIRQ(inx);
}
uint32_t mk_arch_get_sys_clk(void)
{
    extern uint32_t SystemCoreClock;

    return SystemCoreClock;
}
void mk_arch_set_enable_irq_prio(int inx, int sub_prio, int pre_prio)
{
    NVIC_InitTypeDef NVIC_InitStructure;
    NVIC_InitStructure.NVIC_IRQChannel = inx;
    NVIC_InitStructure.NVIC_IRQChannelPreemptionPriority = pre_prio;
    NVIC_InitStructure.NVIC_IRQChannelSubPriority = sub_prio;
    NVIC_InitStructure.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&NVIC_InitStructure);
}
void mk_arch_set_boot_info(void *bi)
{
    boot_info = *((mk_boot_info_t *)bi);
#if 0
    mk_printk("===========================sys partition table============================\n");
    for (int i = 0; i < boot_info.part_table.dev_num; i++)
    {
        flash_dev_desc_t *d = &boot_info.part_table.devs[i];
        mk_printk("dev[%d]: %s  block=%d count=%d rw=(%d,%d)\n", i,
               d->name, (int)d->block_size, (int)d->block_count,
               (int)d->read_size, (int)d->write_size);
    }
    for (int i = 0; i < boot_info.part_table.part_num; i++)
    {
        flash_part_entry_t *e = &boot_info.part_table.entries[i];
        mk_printk("part[%d]: %s  dev=%d start=%d count=%d\n", i,
               e->name ? e->name : "?", (int)e->dev_idx,
               (int)e->start_block, (int)e->block_count);
    }
    mk_printk("=======================================================================\n");
    mk_printk("==============================sys flash info============================\n");
    for (int i = 0; i < boot_info.flash.flash_num; i++)
    {
        mk_printk("[%d]\t[0x%x 0x%x] %dB\n", i,
               boot_info.flash.flash_list[i].addr,
               boot_info.flash.flash_list[i].addr + boot_info.flash.flash_list[i].size - 1,
               boot_info.flash.flash_list[i].size);
    }
    mk_printk("=======================================================================\n");
    mk_printk("==============================sys mem info============================\n");
    for (int i = 0; i < boot_info.mem.mem_num; i++)
    {
        mk_printk("[%d]\t[0x%x 0x%x] %dB\n", i,
               boot_info.mem.mem_list[i].addr,
               boot_info.mem.mem_list[i].addr + boot_info.mem.mem_list[i].size - 1,
               boot_info.mem.mem_list[i].size);
    }
    mk_printk("=======================================================================\n");
#endif
}
mk_boot_info_t *mk_arch_get_boot_info(void)
{
    return &boot_info;
}
void mk_arch_init(void)
{
    SystemInit();
    mpu_init();

    cm_backtrace_init("mkrtos", HARDWARE_VERSION, SOFTWARE_VERSION);

    // RCC_ClocksTypeDef RCC_ClocksStatus;
    // RCC_GetClocksFreq(&RCC_ClocksStatus);
}
// MK_INIT_LOW_HARD(mk_arch_init);

/**
 * @brief Unified system panic entry.
 *
 * Dumps full CmBacktrace diagnostics (registers, call stack, fault analysis)
 * and then halts the system. Call this from any fault handler or unrecoverable
 * error path.
 *
 * @param fault_lr  The LR register value captured at fault handler entry.
 */
void mkrtos_panic(uint32_t fault_lr)
{
    cm_backtrace_fault(fault_lr, cmb_get_sp());
    while (1)
        ;
}

/**
 * @brief Unified fault handler finish — diagnose and recover or halt.
 *
 * Calls cm_backtrace_fault() for full diagnostics, then:
 * - If the fault occurred in user (thread) context (EXC_RETURN bit[2] == 1,
 *   i.e. PSP was active before the fault): kills the entire user task
 *   (all threads) and returns. The caller (fault handler) then does BX LR
 *   to trigger PendSV tail-chain to the next ready thread.
 * - If the fault occurred in kernel or ISR context (EXC_RETURN bit[2] == 0):
 *   prints a message and halts the system (while(1)).
 *
 * @param fault_lr  The LR register value captured at fault handler entry
 *                  (EXC_RETURN encoding per ARMv7-M).
 */
void mkrtos_fault_handler_finish(uint32_t fault_lr)
{
    /*
     * 栈安全守卫：在调用 cm_backtrace_fault 之前检查内核栈余量。
     * cm_backtrace_fault 内部有深度调用栈（print_call_stack 最多 8 帧
     * + fault_diagnosis），若当前内核栈已接近耗尽，跳过诊断直接走
     * kill/halt 路径，避免二次 fault 导致 Lockup。
     */
    {
        mk_thread_t *cur = mk_thread_get_current();
        uint32_t sp = (uint32_t)cmb_get_sp();
        uint32_t safe_min = 0;

        if (cur && cur->k_stack)
        {
            /* 内核栈底 + 512 字节安全余量 */
            safe_min = (uint32_t)cur->k_stack + 512;
        }

        if (sp >= safe_min && safe_min > 0)
        {
            cm_backtrace_fault(fault_lr, sp);
        }
        else
        {
            mk_printk("\n*** Fault: kernel stack too low (SP=0x%lx), "
                      "skipping CmBacktrace ***\n", (unsigned long)sp);
        }
    }

    if (fault_lr & (1UL << 2))
    {
        /* 用户态线程（PSP 活跃）—— 终止整个 task */
        mk_thread_t *self = mk_thread_get_current();
        mk_task_t *task = self ? self->tk : NULL;

        /*
         * 安全检查：若故障线程没有关联的 task，或 task pid 无效，
         * 则只杀当前线程，避免误杀内核资源。
         */
        if (!task || task->pid < 0)
        {
            mk_printk("\n*** Killing current thread (no valid task) ***\n");
            fault_kill_current_thread();
            return;
        }

        /*
         * 遍历 task 的所有线程，对非当前非 IDLE 线程
         * 调用 mk_thread_delete 设置 deferred_cb。
         */
        {
            mk_thread_t *th;

            mk_slist_foreach(th, &task->thread_list, kobj.task_node)
            {
                if (th == self)
                    continue;

                if (mk_thread_get_status(th) & MK_THREAD_IDLE)
                    continue;

                mk_thread_delete(th);
            }
        }

        mk_printk("\n*** Killing user task (pid=%d) due to fault ***\n",
                  (int)task->pid);

        fault_kill_current_thread();
    }
    else
    {
        /* 内核或中断上下文 —— 不可恢复，挂起系统 */
        mk_printk("\n*** Fault in kernel/ISR context — system halted ***\n");
        while (1)
            ;
    }
}
