/**
 * @file time.h
 * @brief POSIX 时间接口 — clock_gettime/settime, gmtime, localtime, mktime, strftime 等
 *
 * 两层实现:
 * - clock_gettime/settime: 通过系统调用进入内核
 * - 其他函数: 纯用户态 epoch↔date 转换 (移植自 musl libc 1.2.6)
 *
 * @author ATShining (1358745329@qq.com)
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 */

#pragma once

#include <stddef.h>
#include <unistd.h>   /* struct timespec */

/* ================================================================
 * 类型定义
 * ================================================================ */

/** POSIX 时间类型: 从 epoch (1970-01-01 00:00:00 UTC) 起的秒数 */
typedef long time_t;

/** 时钟 ID 类型 */
typedef int clockid_t;

/** 微秒有符号类型 */
typedef long suseconds_t;

/*
 * struct timespec 已在 unistd.h 中定义，此处不再重复。
 */

struct timeval
{
    time_t      tv_sec;   /**< 秒    */
    suseconds_t tv_usec;  /**< 微秒  */
};

/**
 * @brief 分解时间结构 (broken-down time)
 *
 * - tm_year: 从 1900 年起 (2026 = 126)
 * - tm_mon:  0-11 (0=Jan)
 * - tm_yday: 年内天数 0-365
 * - tm_isdst: >0 夏令时, 0 不是, <0 未知
 */
struct tm
{
    int tm_sec;    /**< 秒 (0-59, 闰秒可达 60) */
    int tm_min;    /**< 分 (0-59)                */
    int tm_hour;   /**< 时 (0-23)                */
    int tm_mday;   /**< 日 (1-31)                */
    int tm_mon;    /**< 月 (0-11, 0=Jan)         */
    int tm_year;   /**< 年 - 1900                */
    int tm_wday;   /**< 星期几 (0=Sun..6=Sat)    */
    int tm_yday;   /**< 年内天数 (0-365)         */
    int tm_isdst;  /**< 夏令时标志               */
};

/* ================================================================
 * 时钟 ID
 * ================================================================ */

#define CLOCK_REALTIME          0
#define CLOCK_MONOTONIC         1

/* ================================================================
 * 时区全局变量
 * ================================================================ */

/**
 * @brief UTC 时区偏移 (秒)，西为正
 * @note  例如 UTC+8 时区: timezone = -28800
 */
extern long timezone;

/** 夏令时是否生效 */
extern int daylight;

/** 时区名称 (标准/夏令时) */
extern char *tzname[2];

/* ================================================================
 * 系统调用接口 (通过 syscall.h 实现)
 * ================================================================ */

/**
 * @brief 获取时钟时间
 * @param clk_id  CLOCK_REALTIME 或 CLOCK_MONOTONIC
 * @param ts      输出: timespec
 * @return 0 成功, -1 失败 (设置 errno)
 */
int clock_gettime(clockid_t clk_id, struct timespec *ts);

/**
 * @brief 设置时钟时间
 * @param clk_id  仅 CLOCK_REALTIME
 * @param ts      要设置的时间
 * @return 0 成功, -1 失败 (设置 errno)
 */
int clock_settime(clockid_t clk_id, const struct timespec *ts);

/**
 * @brief 获取当前时间 (微秒精度)
 * @param tv  输出: timeval
 * @param tz  时区 (已废弃，传 NULL)
 * @return 0 成功
 */
int gettimeofday(struct timeval *tv, void *tz);

/**
 * @brief 设置系统时间
 * @param tv  要设置的时间
 * @param tz  时区 (已废弃，传 NULL)
 * @return 0 成功, -1 失败
 */
int settimeofday(const struct timeval *tv, void *tz);

/* ================================================================
 * C 标准时间函数 (纯用户态实现)
 * ================================================================ */

/**
 * @brief 返回当前日历时间 (time_t)
 */
time_t time(time_t *t);

/**
 * @brief 计算时间差 (秒)
 */
double difftime(time_t t1, time_t t0);

/**
 * @brief UTC 时间转换为分解时间 (非线程安全)
 */
struct tm *gmtime(const time_t *tp);

/**
 * @brief UTC 时间转换为分解时间 (线程安全)
 */
struct tm *gmtime_r(const time_t *tp, struct tm *result);

/**
 * @brief 本地时间转换为分解时间 (非线程安全)
 */
struct tm *localtime(const time_t *tp);

/**
 * @brief 本地时间转换为分解时间 (线程安全)
 */
struct tm *localtime_r(const time_t *tp, struct tm *result);

/**
 * @brief 分解时间 (本地) 转换为日历时间
 */
time_t mktime(struct tm *tm);

/**
 * @brief 分解时间 (UTC) 转换为日历时间
 */
time_t timegm(struct tm *tm);

/**
 * @brief 格式化分解时间为字符串 (非线程安全)
 * @return 固定格式: "Wed Jun 30 21:49:08 2026\n" (26 字节含 \0)
 */
char *asctime(const struct tm *tm);

/**
 * @brief 格式化分解时间为字符串 (线程安全)
 */
char *asctime_r(const struct tm *tm, char *buf);

/**
 * @brief 格式化日历时间为字符串 (非线程安全)
 */
char *ctime(const time_t *tp);

/**
 * @brief 格式化日历时间为字符串 (线程安全)
 */
char *ctime_r(const time_t *tp, char *buf);

/**
 * @brief 格式化分解时间
 *
 * 支持的格式符:
 *   %Y 年 (4位)    %y 年 (2位)    %m 月 (01-12)
 *   %d 日 (01-31)  %H 时 (00-23)  %I 时 (01-12)
 *   %M 分 (00-59)  %S 秒 (00-59)  %p AM/PM
 *   %a 缩写星期     %A 全称星期
 *   %b 缩写月份     %B 全称月份
 *   %w 星期 (0=Sun) %j 年内天数
 *   %% 百分号
 *
 * @param s    输出缓冲区
 * @param max  缓冲区大小
 * @param fmt  格式字符串
 * @param tm   分解时间
 * @return 输出字符数 (不含 \0)
 */
size_t strftime(char *s, size_t max, const char *fmt, const struct tm *tm);

/**
 * @brief 设置时区 — 解析 TZ 环境变量
 *
 * 支持格式: TZ=UTC-8, TZ=CST-8, TZ=EST5EDT 等
 * 若 TZ 未设置，使用 CONFIG_TZ_DEFAULT_OFFSET 编译常量。
 */
void tzset(void);

/* ================================================================
 * POSIX 定时器接口 (timer_create/settime/gettime/delete/getoverrun)
 *
 * 基于内核高精度软件定时器，通过系统调用实现。
 *
 * 通知机制:
 * - 本 RTOS 无 POSIX 信号，提供 timer_wait() 扩展函数替代。
 * - timer_wait() 阻塞等待定时器到期，每次到期消耗一个通知计数。
 * - 也可通过 timer_gettime() 轮询检查定时器状态。
 * ================================================================ */

/** POSIX 定时器句柄类型 */
typedef int timer_t;

/**
 * @brief 创建 POSIX 定时器
 * @param clock_id  CLOCK_REALTIME 或 CLOCK_MONOTONIC
 * @param sevp      通知事件 (本实现不支持，必须为 NULL)
 * @param timer_id  输出: 定时器句柄
 * @return 0 成功，-1 失败 (errno: EINVAL)
 */
static inline int timer_create(clockid_t clock_id, void *sevp,
                                timer_t *timer_id)
{
    (void)sevp;
    long r = __syscall(SYS_timer_create, clock_id, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    *timer_id = (timer_t)r;
    return 0;
}

/**
 * @brief 设置/武装定时器
 *
 * 若 value->it_value 为 {0,0}，则解除武装（不影响定时器对象）。
 *
 * @param timer_id  定时器句柄
 * @param flags     0 或 TIMER_ABSTIME
 * @param value     新的定时器规格
 * @param ovalue    输出旧的定时器规格 (可为 NULL)
 * @return 0 成功，-1 失败
 */
static inline int timer_settime(timer_t timer_id, int flags,
                                 const struct itimerspec *value,
                                 struct itimerspec *ovalue)
{
    long r = __syscall4(SYS_timer_settime, timer_id, flags,
                        (long)value, (long)ovalue);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 获取定时器剩余时间
 * @param timer_id  定时器句柄
 * @param curr      输出当前定时器规格
 * @return 0 成功，-1 失败
 */
static inline int timer_gettime(timer_t timer_id, struct itimerspec *curr)
{
    long r = __syscall(SYS_timer_gettime, timer_id, (long)curr, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 删除定时器
 *
 * 停止定时器，唤醒所有等待者，释放资源。
 *
 * @param timer_id  定时器句柄
 * @return 0 成功，-1 失败
 */
static inline int timer_delete(timer_t timer_id)
{
    long r = __syscall(SYS_timer_delete, timer_id, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 查询超限计数（查询后清零）
 *
 * 对于周期定时器，若前次到期通知未被消耗，后续到期会累积超限计数。
 *
 * @param timer_id  定时器句柄
 * @return >=0 超限次数，-1 失败
 */
static inline int timer_getoverrun(timer_t timer_id)
{
    long r = __syscall(SYS_timer_getoverrun, timer_id, 0, 0);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}

/**
 * @brief 阻塞等待定时器到期通知（mkrtos-lite 扩展，非 POSIX）
 *
 * 由于本 RTOS 无 POSIX 信号，提供此函数替代通知机制。
 * 每次定时器到期累积一个内部计数：
 * - 若在到期前调用 → 阻塞直到到期或超时
 * - 若在到期后调用 → 立即返回（消耗累积的计数）
 *
 * @param timer_id   定时器句柄
 * @param timeout_ns 等待超时纳秒数，0=不等待，WAIT_FOREVER_NS=永久等待
 * @return 0 成功收到通知，-1 失败 (errno: ETIMEDOUT, EIDRM, EINVAL)
 */
static inline int timer_wait(timer_t timer_id, unsigned long long timeout_ns)
{
    long t_lo = (long)(timeout_ns & 0xFFFFFFFFULL);
    long t_hi = (long)((timeout_ns >> 32) & 0xFFFFFFFFULL);
    long r = __syscall(SYS_timer_wait, timer_id, t_lo, t_hi);
    if (r < 0) { errno = (int)(-r); return -1; }
    return (int)r;
}
