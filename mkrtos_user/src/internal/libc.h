/**
 * @file libc.h
 * @brief 最小化 libc 内部结构
 *
 * 简化自 musl src/internal/libc.h.
 * 仅保留嵌入式环境需要的字段: page_size 等.
 */

#pragma once

#include <stddef.h>
#include <features.h>

struct __libc {
    char can_do_threads;
    char threaded;
    char secure;
    volatile signed char need_locks;
    int threads_minus_1;
    size_t page_size;
};

extern hidden struct __libc __libc;
#define libc __libc

#ifndef PAGE_SIZE
#define PAGE_SIZE libc.page_size
#endif
