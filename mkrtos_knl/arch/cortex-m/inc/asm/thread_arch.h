#pragma once

#include <types.h>

/*
 * 每个线程的内核栈大小。
 * 可通过 Kconfig 中的 CONFIG_KNL_STACK_SIZE 配置，
 * 未配置时默认 4KB。
 */
#define THREAD_KNL_STACK_SIZE CONFIG_KNL_STACK_SIZE
/*
 * 系统启动/init 线程。
 *
 * 启动阶段需要初始化所有子系统（lwIP 协议栈、网络驱动等），
 * 调用链深度远大于正常线程上下文。使用 KN_STACK_SIZE 的 3 倍
 * 作为安全余量，避免因 -O0 编译或大量全局初始化导致的栈溢出
 * Lockup（PC=0, SP<SRAM_BASE 的二次 HardFault）。
 */
#ifdef CONFIG_KNL_TEST
#define THREAD_INIT_STACK_SIZE (CONFIG_KNL_STACK_SIZE)
#else
#define THREAD_INIT_STACK_SIZE (CONFIG_KNL_STACK_SIZE - 1024)
#endif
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
#ifdef MKRTOS_USE_FPU
    /*
     * s16-s31 (d8-d15) 的保存区。Cortex-M4 硬件不保存这些寄存器，
     * 栈上保存有 MSP/PSP 不对称问题，因此存在 TCB 中。
     * 每个 double 8 字节，共 64 字节，8 字节对齐。
     */
    uint64_t fpu_high[8] __attribute__((aligned(8))); // offset 12 (16 for padding)
#endif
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

struct mk_thread;
typedef struct mk_thread mk_thread_t;

void thread_sche_arch(void);
void thread_sche_arch_direct(void);
void thread_knl_ef_set(mk_thread_t *cur_th, void *pc, umword_t rg0);
void thread_exit_arch(void);
void fault_kill_current_thread(void);
void sched_defer_cleanup(mk_thread_t *dying);

/**
 * @brief 设置用户态线程的初始上下文
 *
 * 在用户栈顶部构建 entry_frame_t 和 argc/argv。
 * R9 设为 ram_base 供 start.S 使用。
 * ctrl_reg = 0xFFFFFFFD（非特权 PSP），PC 直接指向入口（不经过 trampoline）。
 *
 * 栈布局（从高地址到低地址）:
 *   user_sp_top + 4    → argv (char **)
 *   user_sp_top        → argc (int)
 *   user_sp_top - 8    → xPSR (硬件帧开始, 0x20 bytes)
 *   ...                → PC, LR, R12, R3-R0
 *   user_sp_top - 0x28 → R11-R4 (手动保存区开始, 0x20 bytes, R9=ram_base)
 *                       ^── th->sp.user_sp 指向此处 (R4)
 *
 * @param th           线程对象
 * @param entry_pc     用户态入口地址
 * @param ram_base     用户 RAM 基地址 → R9
 * @param user_sp_top  用户栈顶地址（栈的最顶端）
 * @param argc         参数个数
 * @param argv         参数向量（必须指向用户可访问的 RAM 区域）
 */
void thread_user_ef_set(mk_thread_t *th, void *entry_pc, umword_t ram_base,
                        void *user_sp_top, int argc, char **argv);
