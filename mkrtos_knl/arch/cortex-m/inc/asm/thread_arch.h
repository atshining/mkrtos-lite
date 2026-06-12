#pragma once

#include <types.h>

typedef struct sp_info
{
    void *user_sp;   //!< 用户态的sp
    void *knl_sp;    //!< 内核sp
    mword_t sp_type; //!< 使用的栈类型
} sp_info_t;

#define SC_REG0 8
#define SC_REG1 9
#define SC_REG2 10
#define SC_REG3 11
#define SC_REG4 0
#define SC_REG5 1
#define SC_REG6 2
#define SC_REG7 3
#define SC_REG8 4
#define SC_REG9 5
#define SC_REG10 6
#define SC_REG11 7
#define SC_REG12 12
#define SC_LR 13
#define SC_PC 14
#define SC_XPSR 15
#define SC_MAX (16)

typedef struct entry_frame
{
    umword_t regs[SC_MAX];
} entry_frame_t;

