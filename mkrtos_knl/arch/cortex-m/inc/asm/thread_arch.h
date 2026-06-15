#pragma once

#include <types.h>

#define THREAD_KNL_STACK_SIZE (1024 * 3)

#define REG0_ADDR 0xE000ED22
#define REG1_ADDR 0xE000ED04

/*
 * PendSV 和 thread_sche_arch_direct 用 LDRD 从 sp_info 加载 user_sp/knl_sp，
 * LDRD 要求源地址 8 字节对齐，因此整个结构体必须 8 字节对齐。
 */
typedef struct __attribute__((aligned(8))) sp_info
{
    void *user_sp;    //!< 用户态的sp (offset 0)
    void *knl_sp;     //!< 内核sp (offset 4)
    mword_t ctrl_reg; //!< 使用的栈类型 (offset 8)
    umword_t primask; //!< 保存的 PRIMASK (offset 12)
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

typedef struct entry_frame_regs
{
    umword_t regs[SC_MAX];
} entry_frame_regs_t;

/**
 * 硬件压栈的内容
 */
typedef struct
{
    umword_t rg0[4]; //!< r0-r3
    umword_t r12;
    umword_t lr;
    umword_t pc;
    umword_t xpsr;
} entry_frame_hard_t;
/**
 * 系统调用的栈内容
 */
typedef struct entry_frame
{
    umword_t regs[8]; //!< r4-r11
    entry_frame_hard_t ef_hard;
} entry_frame_t;

struct thread;
typedef struct thread thread_t;

void thread_sche_arch(void);
void thread_sche_arch_direct(void);
void thread_knl_ef_set(thread_t *cur_th, void *pc, umword_t rg0);
