#pragma once

#define read_reg(addr) (*((volatile umword_t *)(addr)))
#define write_reg(addr, data)                    \
    do                                           \
    {                                            \
        (*((volatile umword_t *)(addr))) = data; \
    } while (0)

//! 读取系统寄存器
#define read_sysreg(reg) ({      \
    umword_t _val;               \
    asm volatile("mrs %0, " #reg \
                 : "=r"(_val));  \
    _val;                        \
})

//! 写入系统寄存器
#define write_sysreg(val, reg) ({                         \
    umword_t _val = (umword_t)val;                        \
    __asm__ __volatile__("msr " #reg ", %0" ::"r"(_val)); \
})
