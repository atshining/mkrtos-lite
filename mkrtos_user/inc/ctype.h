/**
 * @file ctype.h
 * @brief C 标准字符分类与转换函数
 *
 * 实现移植自 musl libc src/ctype/.
 * 嵌入式环境跳过宽字符分类函数 (isw*).
 */

#pragma once

#include <features.h>
#include <locale.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 字符分类 */
int isalnum(int);
int isalpha(int);
int isblank(int);
int iscntrl(int);
int isdigit(int);
int isgraph(int);
int islower(int);
int isprint(int);
int ispunct(int);
int isspace(int);
int isupper(int);
int isxdigit(int);

/* 字符转换 */
int tolower(int);
int toupper(int);

/* ASCII 兼容 (非标准, 但常用) */
int isascii(int);
int toascii(int);

#ifdef __cplusplus
}
#endif
