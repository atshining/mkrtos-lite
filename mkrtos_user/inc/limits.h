/**
 * @file limits.h
 * @brief C 标准整数限制宏 (ARM Cortex-M, ILP32)
 */

#pragma once

/* char */
#define CHAR_BIT    8
#define CHAR_MIN    (-128)
#define CHAR_MAX    127
#define SCHAR_MIN   (-128)
#define SCHAR_MAX   127
#define UCHAR_MAX   255

/* short */
#define SHRT_MIN    (-32768)
#define SHRT_MAX    32767
#define USHRT_MAX   65535

/* int */
#define INT_MIN     (-2147483647 - 1)
#define INT_MAX     2147483647
#define UINT_MAX    4294967295U

/* long (32-bit on ARM) */
#define LONG_MIN    (-2147483647L - 1)
#define LONG_MAX    2147483647L
#define ULONG_MAX   4294967295UL

/* long long */
#define LLONG_MIN   (-9223372036854775807LL - 1)
#define LLONG_MAX   9223372036854775807LL
#define ULLONG_MAX  18446744073709551615ULL

/* 多字节字符 */
#define MB_LEN_MAX  4
