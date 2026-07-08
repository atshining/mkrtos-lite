#pragma once

#include <types.h>
/* ================================================================
 * POSIX Clock IDs
 * ================================================================ */

#define CLOCK_REALTIME          0
#define CLOCK_MONOTONIC         1

/**
 * @brief 将毫秒转换为系统tick数
 * @param ms 毫秒数
 * @return 系统tick数（若ms>0且转换结果为0，则返回1，确保至少等待一个tick）
 */
static inline umword_t mk_time_ms_to_ticks(umword_t ms)
{
    if (ms == 0)
        return 0;
    if (ms == MK_WAIT_FOREVER)
        return MK_WAIT_FOREVER;
    umword_t ticks = (ms * CONFIG_SYS_SCHE_HZ) / 1000;
    return (ticks == 0) ? 1 : ticks;
}

/**
 * @brief 将系统tick数转换为毫秒
 * @param ticks 系统tick数
 * @return 毫秒数
 */
static inline umword_t mk_time_ticks_to_ms(umword_t ticks)
{
    return (ticks * 1000) / CONFIG_SYS_SCHE_HZ;
}

/**
 * @brief 将纳秒转换为系统tick数（向下取整）
 * @param ns 纳秒数
 * @return 系统tick数
 */
static inline umword_t mk_time_ns_to_ticks(uint64_t ns)
{
    if (ns == MK_WAIT_FOREVER_NS)
        return MK_WAIT_FOREVER;
    return (umword_t)(ns / (1000000000ULL / CONFIG_SYS_SCHE_HZ));
}

/**
 * @brief 将系统tick数转换为纳秒
 * @param ticks 系统tick数
 * @return 纳秒数
 */
static inline uint64_t mk_time_ticks_to_ns(umword_t ticks)
{
    return (uint64_t)ticks * (1000000000ULL / CONFIG_SYS_SCHE_HZ);
}

/**
 * @brief 毫秒转纳秒
 */
#define MK_MS_TO_NS(ms)  ((uint64_t)(ms) * 1000000ULL)

/**
 * @brief 纳秒转毫秒（向下取整）
 */
#define MK_NS_TO_MS(ns)  ((ns) / 1000000ULL)

