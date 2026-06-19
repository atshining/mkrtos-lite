/**
 * @file features.h
 * @brief musl libc 兼容层宏定义
 *
 * 该项目从 musl libc 移植了 string/math/stdlib/ctype 库.
 * musl 源码使用了 hidden, weak_alias 等 GCC 扩展,
 * 以及 _Noreturn, __restrict 等 C11 关键字.
 * 此头文件提供这些宏的定义, 确保 musl 代码无需修改即可编译.
 */

#pragma once

#include <stddef.h>

/* ================================================================
 * 符号可见性 (musl 内部使用 hidden 控制符号导出)
 *
 * 在嵌入式静态库场景下, 所有符号默认可见即可.
 * 不强制 hidden 可见性, 以便调试和链接.
 * ================================================================ */
#ifdef __GNUC__
#define hidden          __attribute__((__visibility__("hidden")))
#define weak_alias(old, new) \
    extern __typeof(old) new __attribute__((__weak__, __alias__(#old)))
#else
#define hidden
#define weak_alias(old, new)
#endif

/* ================================================================
 * C11 关键字兼容
 * ================================================================ */
#ifndef _Noreturn
#define _Noreturn _Noreturn
#endif

#ifndef __restrict
#define __restrict restrict
#endif

/* ================================================================
 * musl 内部使用的宏
 * ================================================================ */
#define MKRTOS_LIBC

/* musl 的内部属性宏 */
#ifndef __attribute_const__
#define __attribute_const__ __attribute__((__const__))
#endif

#ifndef __attribute_pure__
#define __attribute_pure__ __attribute__((__pure__))
#endif

#ifndef __attribute_malloc__
#define __attribute_malloc__ __attribute__((__malloc__))
#endif

#ifndef __attribute_used__
#define __attribute_used__ __attribute__((__used__))
#endif

#ifndef __attr_deconst
#define __attr_deconst __attribute_const__
#endif

/* ================================================================
 * musl 内部函数声明 (这些函数在 string 模块间共享)
 * 使用 hidden 可见性避免与公共 API 冲突。
 * ================================================================ */
hidden char *__strchrnul(const char *, int);
hidden char *__stpcpy(char *__restrict, const char *__restrict);
hidden char *__stpncpy(char *__restrict, const char *__restrict, size_t);
hidden void *__memrchr(const void *, int, size_t);

/* ================================================================
 * musl 内联汇编宏
 * ================================================================ */
#define __inline_asm __asm__
#define __inline_volatile_asm __asm__ __volatile__
