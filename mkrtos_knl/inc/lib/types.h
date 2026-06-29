
#pragma once

typedef signed char int8_t;
typedef signed short int16_t;
typedef signed int int32_t;

typedef unsigned char uint8_t;
typedef unsigned short uint16_t;
typedef unsigned int uint32_t;

typedef unsigned long long uint64_t;
typedef long long int64_t;

typedef unsigned long umword_t;
typedef unsigned short uhmword_t;
typedef long mword_t;

typedef signed long int intptr_t;
typedef unsigned long int uintptr_t;

typedef umword_t size_t;
typedef mword_t ssize_t;
typedef umword_t ptr_t;
typedef char bool_t;
typedef unsigned long obj_addr_t;
typedef umword_t uintptr_t;
typedef umword_t addr_t;
typedef umword_t paddr_t;
typedef umword_t vaddr_t;
typedef umword_t obj_handler_t;
typedef umword_t time_t;
typedef umword_t pid_t;
#ifndef NULL
#define NULL ((void *)0)
#endif

#ifndef FALSE
#define FALSE 0
#endif

#ifndef TRUE
#define TRUE (!(FALSE))
#endif

#define WORD_BYTES (sizeof(void *))
#define WORD_BITS (sizeof(void *) * 8)

/**
 * @brief 超时永久等待哨兵值
 *
 * 超时参数语义：0 = 不等待（立即返回），MK_WAIT_FOREVER = 永久等待。
 * 用于 umword_t 类型的 timeout_ticks / timeout_ms 参数。
 */
#define MK_WAIT_FOREVER    ((umword_t)0xFFFFFFFF)

/**
 * @brief 超时永久等待哨兵值（纳秒版本）
 *
 * 用于 uint64_t 类型的 timeout_ns 参数。
 */
#define MK_WAIT_FOREVER_NS ((uint64_t)0xFFFFFFFFFFFFFFFF)
