/**
 * @file fp_arch.h
 * @brief 浮点架构特定定义 (ARM Cortex-M)
 *
 * 在 ARM 上:
 *   - long double == double (均为 IEEE 754 binary64)
 *   - 没有扩展精度浮点
 *   - 不支持 fenv (FENV_SUPPORT=0)
 *
 * 从 musl libm.h 需要引用的架构特定定义.
 */

#pragma once

/* ARM 没有扩展精度 */
#define LDBL_TRUE_MIN   DBL_MIN
#define LDBL_EPSILON    DBL_EPSILON
