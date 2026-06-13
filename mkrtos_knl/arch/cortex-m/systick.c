
#include <arch.h>
#include <thread.h>
// #include <irq.h>

static umword_t sys_tick_cnt;

umword_t sys_tick_cnt_get(void)
{
    return sys_tick_cnt;
}

void SysTick_Handler(void)
{
    // 进行上下文切换
    // if (!thread_sched(TRUE))
    // {
    //     atomic_inc(&thread_get_current()->time_count);
    // }
    sys_tick_cnt++;
    // thread_check_timeout();
    // thread_calc_cpu_usage();?
#if 0
    extern void uart_check_timeover(irq_entry_t * irq);
    uart_check_timeover(irq_get(LOG_INTR_NO));
#endif
}
