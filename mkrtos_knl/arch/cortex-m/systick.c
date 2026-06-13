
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
    sys_tick_cnt++;
    thread_timeout_check();
}
