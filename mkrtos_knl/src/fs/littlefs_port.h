/**
 * @file littlefs_port.h
 * @author ATShining (1358745329@qq.com)
 * @brief LittleFS 移植层 — 内存分配、日志重定向、线程安全
 * @version 0.3
 * @date 2026-06-15
 *
 * @copyright Copyright (c) 2026
 *
 * 通过 LFS_DEFINES 宏引入，在 lfs_util.h 的默认定义之前生效。
 * - LFS_MALLOC/LFS_FREE : 使用内核 kmem
 * - assert              : 使用项目自带的 assert（内联 mk_printk + dumpstack）
 * - LFS_DEBUG/WARN/ERROR: 重定向到内核 mk_printk
 * - LFS_THREADSAFE      : 由 Kconfig (VFS_LITTLEFS_THREADSAFE) 控制
 */
#pragma once

#include <kmem.h>
#include <printk.h>
#include <util.h>
#include <string.h>

/* ================================================================
 * stdbool 修复 — 本项目 stdbool.h 使用 unsigned char 定义 bool
 *
 * C99 _Bool 能正确将任何非零值转为 1，而 unsigned char 在
 * (bool)0x80000000 时会被截断为 0，导致 lfs_init 断言失败。
 * ================================================================ */
#ifdef bool
#undef bool
#endif
#define bool _Bool

/* ================================================================
 * 标准库补丁 — 项目缺少 strspn / strcspn
 *
 * littlefs 的 lfs_path_getname / lfs_path_islast 依赖这两个函数
 * 进行路径解析。本项目 string.h 未包含它们，在此以 static inline 提供。
 * ================================================================ */

static inline size_t strspn(const char *s, const char *accept)
{
    size_t n = 0;
    while (s[n] && strchr(accept, s[n])) n++;
    return n;
}

static inline size_t strcspn(const char *s, const char *reject)
{
    size_t n = 0;
    while (s[n] && !strchr(reject, s[n])) n++;
    return n;
}

/* ================================================================
 * 内存分配 — 使用内核 kmem
 * ================================================================ */
#define LFS_MALLOC(sz)  mk_kmem_alloc(sz)
#define LFS_FREE(p)     mk_kmem_free(p)

/* ================================================================
 * 断言 — 使用项目自带 assert.h（mk_printk + dumpstack + 死循环）
 * ================================================================ */
/* LFS_NO_ASSERT 不定义，启用断言 */

/* ================================================================
 * 禁用编译器内建函数 — 使用纯 C 回退
 *
 * GCC 的 __builtin_popcount/__builtin_clz 在 -nostdlib 下需要外部
 * 辅助函数 (__popcountsi2 等)。定义此标志使用 littlefs 自带的 C 实现。
 * ================================================================ */
#define LFS_NO_INTRINSICS

/* ================================================================
 * 跟踪日志 — 默认关闭（需要时定义 LFS_YES_TRACE）
 * ================================================================ */
#ifndef LFS_TRACE
#define LFS_TRACE(...)
#endif

/* ================================================================
 * 调试日志 — 重定向到内核 mk_printk
 *
 * mk_printk 不自动追加换行，格式末尾显式添加 \n。
 * 尾部的 "" 参数用于吸收空参数列表，确保 fmt 始终有效。
 * ================================================================ */
#ifndef LFS_DEBUG
#define LFS_DEBUG_(fmt, ...) \
    mk_printk("%s:%d:debug: " fmt "%s\n", __FILE__, __LINE__, __VA_ARGS__)
#define LFS_DEBUG(...) LFS_DEBUG_(__VA_ARGS__, "")
#endif

/* ================================================================
 * 警告日志
 * ================================================================ */
#ifndef LFS_WARN
#define LFS_WARN_(fmt, ...) \
    mk_printk("%s:%d:warn: " fmt "%s\n", __FILE__, __LINE__, __VA_ARGS__)
#define LFS_WARN(...) LFS_WARN_(__VA_ARGS__, "")
#endif

/* ================================================================
 * 错误日志
 * ================================================================ */
#ifndef LFS_ERROR
#define LFS_ERROR_(fmt, ...) \
    mk_printk("%s:%d:error: " fmt "%s\n", __FILE__, __LINE__, __VA_ARGS__)
#define LFS_ERROR(...) LFS_ERROR_(__VA_ARGS__, "")
#endif

/* ================================================================
 * 线程安全 — 由 Kconfig 控制
 * 启用后 lfs_config 必须提供 lock/unlock 回调
 * ================================================================ */
#if IS_ENABLED(CONFIG_VFS_LITTLEFS_THREADSAFE)
#define LFS_THREADSAFE
#endif

#define LFS_NAME_MAX 32
