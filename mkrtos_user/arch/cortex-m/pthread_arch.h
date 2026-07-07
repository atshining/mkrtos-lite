/**
 * @file pthread_arch.h
 * @brief pthread 体系结构相关初始化 (Cortex-M)
 *
 * 提供 __pthread_trampoline 中所需的体系结构特定操作（FPU 清零等），
 * 将硬件相关细节隔离在 arch 层，pthread.c 保持通用。
 */
#pragma once

/**
 * @brief 新线程蹦床中的体系结构初始化
 *
 * 在 __pthread_trampoline 中、调用用户入口函数之前执行。
 * 当前实现：清零 s0-s15 FPU 寄存器 + FPSCR，防止前一线程的
 * FPU 状态泄漏到新线程。
 */
static inline void pthread_trampoline_arch_init(void)
{
#ifdef MKRTOS_USE_FPU
    /*
     * 清零全部单精度 FPU 寄存器（s0-s15）+ FPSCR。
     * 使用 vsub.f32 sN,sN,sN 自减清零，不依赖整数寄存器
     * （SVC 调用后 r0-r3 已被内核修改，不可用作 vmov 的源操作数）。
     */
    __asm__ __volatile__(
        "vsub.f32 s0,  s0,  s0\n"
        "vsub.f32 s1,  s1,  s1\n"
        "vsub.f32 s2,  s2,  s2\n"
        "vsub.f32 s3,  s3,  s3\n"
        "vsub.f32 s4,  s4,  s4\n"
        "vsub.f32 s5,  s5,  s5\n"
        "vsub.f32 s6,  s6,  s6\n"
        "vsub.f32 s7,  s7,  s7\n"
        "vsub.f32 s8,  s8,  s8\n"
        "vsub.f32 s9,  s9,  s9\n"
        "vsub.f32 s10, s10, s10\n"
        "vsub.f32 s11, s11, s11\n"
        "vsub.f32 s12, s12, s12\n"
        "vsub.f32 s13, s13, s13\n"
        "vsub.f32 s14, s14, s14\n"
        "vsub.f32 s15, s15, s15\n"
        ::: "memory"
    );
    __asm__ __volatile__(
        "mov r0, #0\n"
        "vmsr fpscr, r0\n"
        ::: "r0", "memory"
    );
#else
    (void)0;
#endif
}
