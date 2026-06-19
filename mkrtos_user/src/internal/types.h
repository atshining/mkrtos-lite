/**
 * @file types.h
 * @brief 项目级基础类型定义 (从原 lib/types.h 迁移)
 *
 * 标准整数类型已移至 inc/stdint.h, inc/stddef.h.
 * 此文件保留项目级类型别名 (umword_t, bool_t 等).
 */

#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* 字长类型 */
typedef unsigned long       umword_t;
typedef unsigned short      uhmword_t;
typedef long                mword_t;

/* 指针/地址类型 */
typedef umword_t            ptr_t;
typedef unsigned long       obj_addr_t;
typedef umword_t            addr_t;
typedef umword_t            paddr_t;
typedef umword_t            vaddr_t;
typedef umword_t            obj_handler_t;

/* 时间/PID (与内核类型兼容) */
typedef umword_t            time_t;
typedef int                 pid_t;

#ifndef FALSE
#define FALSE 0
#endif

#ifndef TRUE
#define TRUE (!(FALSE))
#endif

#define WORD_BYTES (sizeof(void *))
#define WORD_BITS  (sizeof(void *) * 8)
