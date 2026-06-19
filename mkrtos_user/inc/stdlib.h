/**
 * @file stdlib.h
 * @brief C 标准库: 转换、内存分配、排序、算术
 *
 * 实现移植自 musl libc (atoi/qsort/abs 等) + TLSF (malloc).
 * 嵌入式环境跳过: system(), getenv(), locale, 宽字符转换.
 */

#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================
 * 数值转换
 * ================================================================ */
int        atoi(const char *);
long       atol(const char *);
long long  atoll(const char *);
double     atof(const char *);

long       strtol(const char *__restrict, char **__restrict, int);
unsigned long strtoul(const char *__restrict, char **__restrict, int);
long long  strtoll(const char *__restrict, char **__restrict, int);
unsigned long long strtoull(const char *__restrict, char **__restrict, int);

/* ================================================================
 * 内存分配 (基于 TLSF)
 * ================================================================ */
void *malloc(size_t);
void  free(void *);
void *calloc(size_t, size_t);
void *realloc(void *, size_t);
void *aligned_alloc(size_t, size_t);

/* ================================================================
 * 排序与搜索
 * ================================================================ */
void  qsort(void *, size_t, size_t, int (*)(const void *, const void *));
void *bsearch(const void *, const void *, size_t, size_t, int (*)(const void *, const void *));

/* ================================================================
 * 算术
 * ================================================================ */
int        abs(int);
long       labs(long);
long long  llabs(long long);

typedef struct { int quot, rem; } div_t;
typedef struct { long quot, rem; } ldiv_t;
typedef struct { long long quot, rem; } lldiv_t;

div_t   div(int, int);
ldiv_t  ldiv(long, long);
lldiv_t lldiv(long long, long long);

/* ================================================================
 * 常量
 * ================================================================ */
#define EXIT_FAILURE 1
#define EXIT_SUCCESS 0

#define RAND_MAX 2147483647
#define MB_CUR_MAX 4

#ifdef __cplusplus
}
#endif
