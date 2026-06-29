/**
 * @file malloc.c
 * @brief 标准 malloc/free/calloc/realloc 实现
 *
 * 基于 TLSF (Two-Level Segregated Fit) 分配器.
 *
 * 使用链接脚本定义的堆空间:
 *   __heap_start__ ~ __heap_end__
 *   位于 .bss 段的 .bss.heap 节.
 *
 * 在首次调用 malloc 时懒初始化 TLSF 实例.
 * 当前为单线程简化实现 (锁为空桩).
 */

#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <sync.h>
#include "tlsf.h"

/* ================================================================
 * 链接脚本符号 — 堆空间边界
 * ================================================================ */
extern char __heap_start__[];
extern char __heap_end__[];

/* ================================================================
 * 全局 TLSF 实例 (懒初始化)
 * ================================================================ */
static tlsf_t g_tlsf;
static char g_tlsf_ready = 0;
static int g_tlsf_lock;

static void __malloc_init(void)
{
    if (g_tlsf_ready)
        return;

    size_t pool_size = (size_t)(__heap_end__ - __heap_start__);
    if (pool_size < tlsf_size() + tlsf_pool_overhead() + tlsf_block_size_min()) {
        /* 堆空间不足, 无法初始化 TLSF */
        return;
    }

    g_tlsf_lock = mutex_create();
    if (g_tlsf_lock < 0)
    {
        g_tlsf_ready = 0;
        return;
    }
    g_tlsf = tlsf_create_with_pool(__heap_start__, pool_size);
    g_tlsf_ready = 1;

}

/* ================================================================
 * 线程安全锁 (TODO: 多线程环境需实现)
 * ================================================================ */
static void __lock_malloc(void)
{
    mutex_lock(g_tlsf_lock, WAIT_FOREVER);
}

static void __unlock_malloc(void)
{
    mutex_unlock(g_tlsf_lock);
}

/* ================================================================
 * 标准 malloc/free/calloc/realloc
 * ================================================================ */

void *malloc(size_t size)
{
    if (!size)
        return NULL;

    if (!g_tlsf_ready)
        __malloc_init();
    if (!g_tlsf)
        return NULL;

    __lock_malloc();
    void *ptr = tlsf_malloc(g_tlsf, size);
    __unlock_malloc();
    return ptr;
}

void free(void *ptr)
{
    if (!ptr || !g_tlsf)
        return;

    __lock_malloc();
    tlsf_free(g_tlsf, ptr);
    __unlock_malloc();
}

void *calloc(size_t nmemb, size_t size)
{
    /* 检查溢出 */
    size_t total;
    if (__builtin_mul_overflow(nmemb, size, &total))
        return NULL;

    void *ptr = malloc(total);
    if (ptr)
        memset(ptr, 0, total);
    return ptr;
}

void *realloc(void *ptr, size_t size)
{
    if (!ptr)
        return malloc(size);

    if (!size) {
        free(ptr);
        return NULL;
    }

    if (!g_tlsf)
        return NULL;

    __lock_malloc();
    ptr = tlsf_realloc(g_tlsf, ptr, size);
    __unlock_malloc();
    return ptr;
}

void *aligned_alloc(size_t alignment, size_t size)
{
    /* C11 7.22.3.1: alignment 必须是 2 的幂 */
    if (!size || !alignment || (alignment & (alignment - 1)) != 0)
        return NULL;

    if (!g_tlsf_ready)
        __malloc_init();
    if (!g_tlsf)
        return NULL;

    __lock_malloc();
    void *ptr = tlsf_memalign(g_tlsf, alignment, size);
    __unlock_malloc();
    return ptr;
}
