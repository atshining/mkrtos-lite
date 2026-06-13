#pragma once

#include <types.h>
#define sti()                     \
    do                            \
    {                             \
        write_sysreg(0, PRIMASK); \
    } while (0)
#define cli()                     \
    do                            \
    {                             \
        write_sysreg(1, PRIMASK); \
    } while (0)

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