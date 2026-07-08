/**
 * @file atomic.h
 * @brief 原子操作 (从 musl arch/arm/atomic_arch.h 移植)
 *
 * 针对 ARMv7-M (Cortex-M3/M4) 提供:
 *   - a_cas: 原子比较并交换
 *   - a_barrier: 内存屏障
 *   - a_clz_32: 前导零计数 (CLZ 指令)
 *
 * ARMv7-M 支持 ldrex/strex 和 clz 指令 (Thumb-2).
 */

#pragma once

#include <stdint.h>

/* ARMv7-M / ARMv6T2+ 使用 ldrex/strex */
#if __ARM_ARCH_7M__ || __ARM_ARCH_7EM__ || __ARM_ARCH >= 7 || __ARM_ARCH_6T2__ || __ARM_ARCH_8M_MAIN__

#define a_ll a_ll
static inline int a_ll(volatile int *p)
{
    int v;
    __asm__ __volatile__ ("ldrex %0, %1" : "=r"(v) : "Q"(*p));
    return v;
}

#define a_sc a_sc
static inline int a_sc(volatile int *p, int v)
{
    int r;
    __asm__ __volatile__ ("strex %0,%2,%1" : "=&r"(r), "=Q"(*p) : "r"(v) : "memory");
    return !r;
}

#define a_barrier a_barrier
static inline void a_barrier(void)
{
    __asm__ __volatile__ ("dmb ish" : : : "memory");
}

#define a_pre_llsc  a_barrier
#define a_post_llsc a_barrier

#else
/* 无 ldrex/strex 的旧架构 (ARMv5/ARMv6) — 使用全局 asm 辅助 */
#error "Atomic operations not supported for this architecture"
#endif

/* CAS 使用 ldrex/strex 循环 */
#define a_cas a_cas
static inline int a_cas(volatile int *p, int t, int s)
{
    int old;
    do {
        a_barrier();
        old = a_ll(p);
        if (old != t) {
            a_barrier();
            return old;
        }
    } while (!a_sc(p, s));
    return t;
}

/* CLZ — ARMv5+ Thumb-2 均支持 */
#define a_clz_32 a_clz_32
static inline int a_clz_32(uint32_t x)
{
    __asm__ ("clz %0, %1" : "=r"(x) : "r"(x));
    return x;
}

/* RBIT + CLZ = CTZ (ARMv6T2+) */
#if __ARM_ARCH_7M__ || __ARM_ARCH_7EM__ || __ARM_ARCH >= 7 || __ARM_ARCH_6T2__ || __ARM_ARCH_8M_MAIN__
#define a_ctz_32 a_ctz_32
static inline int a_ctz_32(uint32_t x)
{
    uint32_t xr;
    __asm__ ("rbit %0, %1" : "=r"(xr) : "r"(x));
    return a_clz_32(xr);
}
#endif

/* 32-bit ARM: unsigned long == uint32_t */
#define a_ctz_l a_ctz_32

/* 32-bit ARM: 64-bit CLZ 拆为两个 32-bit CLZ */
static inline int a_clz_64(uint64_t x)
{
    uint32_t hi = x >> 32;
    if (hi) return a_clz_32(hi);
    return 32 + a_clz_32((uint32_t)x);
}
