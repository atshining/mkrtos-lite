/**
 * @file string.h
 * @brief C 标准字符串处理函数声明
 *
 * 实现移植自 musl libc src/string/.
 * 嵌入式环境跳过宽字符 (wchar) 函数.
 */

#pragma once

#include <features.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================
 * 内存操作
 * ================================================================ */
void *memcpy(void *__restrict, const void *__restrict, size_t);
void *memmove(void *, const void *, size_t);
void *memset(void *, int, size_t);
int   memcmp(const void *, const void *, size_t);
void *memchr(const void *, int, size_t);
void *memrchr(const void *, int, size_t);
void *memccpy(void *__restrict, const void *__restrict, int, size_t);
void *mempcpy(void *__restrict, const void *__restrict, size_t);
void *memmem(const void *, size_t, const void *, size_t);

/* ================================================================
 * 字符串操作
 * ================================================================ */
size_t strlen(const char *);
size_t strnlen(const char *, size_t);
int    strcmp(const char *, const char *);
int    strncmp(const char *, const char *, size_t);
int    strcasecmp(const char *, const char *);
int    strncasecmp(const char *, const char *, size_t);
int    strverscmp(const char *, const char *);

char  *strcpy(char *__restrict, const char *__restrict);
char  *strncpy(char *__restrict, const char *__restrict, size_t);
size_t strlcpy(char *__restrict, const char *__restrict, size_t);
char  *strcat(char *__restrict, const char *__restrict);
char  *strncat(char *__restrict, const char *__restrict, size_t);
size_t strlcat(char *__restrict, const char *__restrict, size_t);
char  *stpcpy(char *__restrict, const char *__restrict);
char  *stpncpy(char *__restrict, const char *__restrict, size_t);

char  *strchr(const char *, int);
char  *strrchr(const char *, int);
char  *strchrnul(const char *, int);
char  *strstr(const char *, const char *);
char  *strcasestr(const char *, const char *);
char  *strpbrk(const char *, const char *);
char  *strsep(char **, const char *);
char  *strtok(char *__restrict, const char *__restrict);
char  *strtok_r(char *__restrict, const char *__restrict, char **__restrict);
size_t strspn(const char *, const char *);
size_t strcspn(const char *, const char *);

char  *strdup(const char *);
char  *strndup(const char *, size_t);

#if defined(_BSD_SOURCE) || defined(_GNU_SOURCE) || defined(MKRTOS_LIBC)
/* BSD 兼容函数 */
void   bcopy(const void *, void *, size_t);
void   bzero(void *, size_t);
int    bcmp(const void *, const void *, size_t);
void   explicit_bzero(void *, size_t);
char  *index(const char *, int);
char  *rindex(const char *, int);
#endif

/* ================================================================
 * 其他
 * ================================================================ */
char *strerror(int);
char *strsignal(int);
int   strerror_r(int, char *, size_t);
void  swab(const void *__restrict, void *__restrict, ssize_t);

#ifdef __cplusplus
}
#endif
