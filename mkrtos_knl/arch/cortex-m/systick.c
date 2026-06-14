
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
    bool_t sched = FALSE;

    sys_tick_cnt++;
    sched = thread_timeout_check();
    thread_schedule();
}
