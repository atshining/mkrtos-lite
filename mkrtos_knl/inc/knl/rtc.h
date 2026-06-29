/**
 * @file rtc.h
 * @brief RTC 子系统公共头文件 — 硬件无关的 ioctl 命令、时间结构体和核心 API
 * @author ATShining (1358745329@qq.com)
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */

#pragma once

#include <stdint.h>
#include <stddef.h>
#include <types.h>

/**
 * @brief POSIX timespec — 用于 syscall 参数传递
 *
 * 与用户态 struct timespec 二进制兼容。
 */
struct timespec
{
    long tv_sec;   /**< 秒   */
    long tv_nsec;  /**< 纳秒  */
};

/**
 * @brief RTC 时间结构体 (二进制格式，硬件无关)
 *
 * 字段语义与 POSIX struct tm 对齐:
 *  - tm_year: 从 1900 年起 (2026 = 126)
 *  - tm_mon:  1-12 (注意: 与 struct tm 的 0-11 不同)
 *  - tm_wday: 0=Sun .. 6=Sat
 */
typedef struct mk_rtc_time
{
    uint8_t tm_sec;   /**< 秒 (0-59)     */
    uint8_t tm_min;   /**< 分 (0-59)     */
    uint8_t tm_hour;  /**< 时 (0-23)     */
    uint8_t tm_mday;  /**< 日 (1-31)     */
    uint8_t tm_mon;   /**< 月 (1-12)     */
    uint8_t tm_year;  /**< 年 - 1900     */
    uint8_t tm_wday;  /**< 星期 (0=Sun)  */
} mk_rtc_time_t;

/* ================================================================
 * ioctl 命令
 * ================================================================ */

/** 读取当前时间 (mk_rtc_time_t *) */
#define MK_RTC_IOC_RD_TIME    0x01

/** 设置时间 (const mk_rtc_time_t *) */
#define MK_RTC_IOC_SET_TIME   0x02

/** 读取闹钟 A (mk_rtc_time_t *) */
#define MK_RTC_IOC_RD_ALARM   0x03

/** 设置闹钟 A (const mk_rtc_time_t *) */
#define MK_RTC_IOC_SET_ALARM  0x04

/** 清除闹钟 A 中断标志 */
#define MK_RTC_IOC_ALARM_ACK  0x05

/* ================================================================
 * 内核全局 API — 供 syscall 层直接调用
 * ================================================================ */

/**
 * @brief 从 RTC 硬件读取当前时间
 *
 * @param t  输出: 时间结构体
 * @return 0 成功，负值为错误码
 */
int rtc_read_time(mk_rtc_time_t *t);

/**
 * @brief 将时间写入 RTC 硬件
 *
 * @param t  要设置的时间
 * @return 0 成功，负值为错误码
 */
int rtc_write_time(const mk_rtc_time_t *t);

/**
 * @brief mk_rtc_time_t → Unix epoch 秒数转换
 *
 * 移植自 musl libc 1.2.6 — __year_to_secs + __month_to_secs。
 * 返回从 1970-01-01 00:00:00 UTC 起的秒数。
 *
 * @param rt RTC 时间（tm_mon 为 1-12）
 * @return epoch 秒数
 */
long long rtc_to_epoch(const mk_rtc_time_t *rt);

/**
 * @brief Unix epoch 秒数 → mk_rtc_time_t 转换
 *
 * 移植自 musl libc 1.2.6 — __secs_to_tm.c。
 * 注意：mk_rtc_time_t 的 tm_mon 是 1-12，而 musl struct tm 的 tm_mon 是 0-11。
 *
 * @param t  epoch 秒数
 * @param rt 输出 RTC 时间
 * @return 0 成功
 */
int epoch_to_rtc(long long t, mk_rtc_time_t *rt);

/* ================================================================
 * POSIX Clock IDs
 * ================================================================ */

#define CLOCK_REALTIME          0
#define CLOCK_MONOTONIC         1
