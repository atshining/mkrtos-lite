/**
 * @file stdio.h
 * @brief 最小化标准 I/O 声明
 *
 * 当前不完整移植 musl stdio.
 * 仅提供足够编译 tlsf 和 stdlib 的最小声明.
 * 用户应用可提供自定义 printf 实现.
 */

#pragma once

#include <stddef.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 常量 */
#undef EOF
#define EOF (-1)

/* 基本 I/O 函数声明 (由应用或调试库提供实现) */
int printf(const char *restrict fmt, ...);
int sprintf(char *restrict buf, const char *restrict fmt, ...);
int snprintf(char *restrict buf, size_t size, const char *restrict fmt, ...);
int puts(const char *);

/* FILE 类型桩 */
typedef struct _IO_FILE FILE;

#ifdef __cplusplus
}
#endif
