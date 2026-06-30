/**
 * @file arch.h
 * @author ATShining (1358745329@qq.com)
 * @brief
 * @version 0.1
 * @date 2023-10-04
 *
 * @copyright Copyright (c) 2023
 *
 */
#pragma once

#include <types.h>
#include <arch.h>
#include <boot_info.h>
#include <asm/regs.h>
#include <asm/irq.h>
#include <asm/context.h>


#define flush_all_tlb()
#define _dmb(ins) asm volatile("dmb" : : : "memory")
#define _dsb(ins) asm volatile("dsb" : : : "memory")
#define _isb(inx) asm volatile("isb" : : : "memory")
#define PAGE_SHIFT CONFIG_PAGE_SHIFT
#define cpu_sleep() asm volatile("wfi" : : : "memory")

#define is_run_knl()           \
    ({                         \
        umword_t ret;          \
        __asm__ __volatile__(  \
            "mov     %0, lr\n" \
            : "=r"(ret)        \
            :                  \
            :);                \
        ((ret & 0x4) ? 0 : 1); \
    })

static inline umword_t arch_get_sp(void)
{
    umword_t ret;
    __asm__ __volatile__(
        "mov     %0, sp\n"
        : "=r"(ret)
        :
        :);
    return ret;
}

__attribute__((always_inline)) static __inline uint32_t cmb_get_lr(void)
{
    uint32_t result;
    __asm volatile("mov %0, lr" : "=r"(result));
    return (result);
}
static inline void arch_set_knl_sp(umword_t sp)
{
    write_sysreg(sp, msp);
    _dsb(-);
    _isb(-);
}
static inline umword_t arch_get_knl_sp(void)
{
    return read_sysreg(msp);
}
static inline void arch_set_user_sp(umword_t sp)
{
    write_sysreg(sp, psp);
    _dsb(-);
    _isb(-);
}
static inline umword_t arch_get_user_sp(void)
{
    return read_sysreg(psp);
}
void mk_arch_disable_irq(int inx);
void mk_arch_enable_irq(int inx);
void mk_arch_set_enable_irq_prio(int inx, int sub_prio, int pre_prio);
static inline int mk_arch_get_current_cpu_id(void)
{
    return 0;
}


static inline __attribute__((optimize(0))) void preemption(void)
{
    sti();
    cli();
}


static inline void dumpstack(void)
{
}
void mk_sys_startup(void);
void mk_sys_reset(void);
void mk_arch_set_boot_info(void *bi);
mk_boot_info_t *mk_arch_get_boot_info(void);
// systick.c
umword_t mk_sys_tick_cnt_get(void);

uint32_t mk_arch_get_sys_clk(void);

/* High-resolution time base (ns precision) */
uint64_t mk_time_now_ns(void);
void mk_time_init_ns(void);
void mk_time_advance_to(uint64_t target_ns);
void mk_time_reset_ns(void);
bool_t mk_systick_is_armed(void);
umword_t mk_systick_isr_count(void);

/* Full tickless (dynamic tick) — 当新定时器/超时加入时重新编程 SysTick */
void mk_systick_reprogram(void);
void mk_arch_init(void);

/* Unified panic entry — dumps CmBacktrace diagnostics and halts */
void mkrtos_panic(uint32_t fault_lr);

/*
 * Unified fault handler finish — diagnose, then either kill user task
 * (if fault occurred in thread/PSP context) or halt (kernel/ISR context).
 */
void mkrtos_fault_handler_finish(uint32_t fault_lr);

extern void *_sstack;
extern void *_estack;
