#pragma once

#include <types.h>
#define sti()                                             \
    do                                                    \
    {                                                     \
        __asm__ __volatile__("CPSIE   I" : : : "memory"); \
    } while (0)
#define cli()                                             \
    do                                                    \
    {                                                     \
        __asm__ __volatile__("CPSID   I" : : : "memory"); \
    } while (0)
static inline umword_t intr_status(void)
{
    return read_sysreg(PRIMASK);
}
static inline umword_t arch_get_irq_hard_num(void)
{
    umword_t num;
    __asm__ __volatile__(
        "mrs %0,IPSR"
        : "=r"(num)
        :
        :);
    return num;
}
