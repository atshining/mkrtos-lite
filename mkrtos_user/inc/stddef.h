/**
 * @file stddef.h
 * @brief C 标准定义: size_t, NULL, offsetof
 */

#pragma once

/* ARM ILP32: size_t = unsigned long, 与内核类型系统一致 */
typedef unsigned long size_t;
typedef long          ssize_t;
typedef long          ptrdiff_t;

#ifndef NULL
#define NULL ((void *)0)
#endif

#define offsetof(type, member) __builtin_offsetof(type, member)

/* C11 max_align_t */
typedef struct {
    long long __ll;
    long double __ld;
} max_align_t;

/* wchar_t 由编译器内置定义, 但 ARM EABI 中 sizeof(wchar_t) == 4 */
#ifndef __cplusplus
typedef unsigned int wchar_t;
#endif
