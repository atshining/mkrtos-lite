/**
 * @file fenv.h
 * @brief 浮点环境桩 (ARM Cortex-M 不支持完整 fenv)
 *
 * musl math 库部分函数引用 fenv 函数 (如 feclearexcept),
 * 但 Cortex-M 不支持浮点异常处理. 提供空实现桩.
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* 浮点异常标志 */
#define FE_INVALID    1
#define FE_DIVBYZERO  2
#define FE_OVERFLOW   4
#define FE_UNDERFLOW  8
#define FE_INEXACT    16
#define FE_ALL_EXCEPT (FE_INVALID|FE_DIVBYZERO|FE_OVERFLOW|FE_UNDERFLOW|FE_INEXACT)

/* 舍入模式 */
#define FE_TONEAREST  0
#define FE_UPWARD     1
#define FE_DOWNWARD   2
#define FE_TOWARDZERO 3

typedef unsigned int fenv_t;
typedef unsigned int fexcept_t;

static inline int feclearexcept(int __e) { (void)__e; return 0; }
static inline int feraiseexcept(int __e) { (void)__e; return 0; }
static inline int fetestexcept(int __e)  { (void)__e; return 0; }
static inline int fegetround(void)        { return FE_TONEAREST; }
static inline int fesetround(int __r)     { (void)__r; return 0; }
static inline int fegetenv(fenv_t *__e)   { (void)__e; return 0; }
static inline int fesetenv(const fenv_t *__e) { (void)__e; return 0; }
static inline int feholdexcept(fenv_t *__e)   { (void)__e; return 0; }
static inline int feupdateenv(const fenv_t *__e) { (void)__e; return 0; }

#ifdef __cplusplus
}
#endif
