/**
 * @file time.c
 * @brief POSIX 时间库实现 — epoch↔date 转换、格式化、时区
 *
 * 移植自 musl libc 1.2.6 的核心算法:
 * - __secs_to_tm:  epoch → struct tm (基于 2000-03-01 LEAPOCH)
 * - __year_to_secs: year → seconds (双路径: 快速 + 通用)
 * - __month_to_secs: month → year-seconds (查表)
 * - __tm_to_secs:   struct tm → epoch
 *
 * 平台: mkrtos-lite 用户态 (不依赖任何外部库)
 *
 * @author ATShining (1358745329@qq.com)
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 */

#include <time.h>
#include <syscall.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

/* ================================================================
 * 时区全局变量
 * ================================================================ */

long timezone = 0;        /* UTC 偏移秒 (west-positive) */
int  daylight = 0;
char *tzname[2] = { "UTC", "" };
static int tz_initialized = 0;

/* ================================================================
 * epoch↔date 转换核心 (移植自 musl 1.2.6)
 * ================================================================ */

/**
 * @brief 年份 → 从 UNIX epoch 起的秒数
 *
 * 移植自 musl/src/time/__year_to_secs.c。
 * 快速路径覆盖 1902-2038，通用路径支持任意年份。
 */
static long long year_to_secs(long long year, int *is_leap)
{
    /* 快速路径: year 在 1902..2038 内，无除法 */
    if (year - 2ULL <= 136) {
        int y = (int)year;
        int leaps = (y - 68) >> 2;
        if (!((y - 68) & 3)) {
            leaps--;
            if (is_leap) *is_leap = 1;
        } else if (is_leap) *is_leap = 0;
        return 31536000LL * (y - 70) + 86400LL * leaps;
    }

    /* 通用路径: 以 year-100 为基准，400 年周期分解 */
    int cycles, centuries, leaps, rem;
    cycles = (int)((year - 100) / 400);
    rem = (int)((year - 100) % 400);
    if (rem < 0) { cycles--; rem += 400; }
    if (!rem) {
        if (is_leap) *is_leap = 1;
        centuries = 0; leaps = 0;
    } else {
        if (rem >= 200) {
            if (rem >= 300) { centuries = 3; rem -= 300; }
            else { centuries = 2; rem -= 200; }
        } else {
            if (rem >= 100) { centuries = 1; rem -= 100; }
            else centuries = 0;
        }
        if (!rem) {
            if (is_leap) *is_leap = 0;
            leaps = 0;
        } else {
            leaps = rem / 4;
            rem %= 4;
            if (is_leap) *is_leap = !rem;
        }
    }

    leaps += 97 * cycles + 24 * centuries - (is_leap ? *is_leap : 0);

    return (year - 100) * 31536000LL + (long long)leaps * 86400LL
           + 946684800LL + 86400LL;
}

/**
 * @brief 月份 → 从 1 月 1 日起的秒数
 *
 * 移植自 musl/src/time/__month_to_secs.c。
 */
static int month_to_secs(int month, int is_leap)
{
    static const int secs_through_month[] = {
        0, 31*86400, 59*86400, 90*86400,
        120*86400, 151*86400, 181*86400, 212*86400,
        243*86400, 273*86400, 304*86400, 334*86400 };
    int t = secs_through_month[month];
    if (is_leap && month >= 2) t += 86400;
    return t;
}

/**
 * @brief struct tm → Unix 时间戳
 *
 * 移植自 musl/src/time/__tm_to_secs.c。
 */
static long long tm_to_secs(const struct tm *tm)
{
    int is_leap;
    long long year = (long long)tm->tm_year; /* tm_year = year - 1900 (musl 原生格式) */
    int month = tm->tm_mon;

    /* 处理月份溢出 */
    if (month >= 12 || month < 0) {
        int adj = month / 12;
        month %= 12;
        if (month < 0) { adj--; month += 12; }
        year += adj;
    }

    long long t = year_to_secs(year, &is_leap);
    t += month_to_secs(month, is_leap);
    t += 86400LL * (tm->tm_mday - 1);
    t += 3600LL * tm->tm_hour;
    t += 60LL * tm->tm_min;
    t += tm->tm_sec;
    return t;
}

/**
 * @brief Unix 时间戳 → struct tm
 *
 * 移植自 musl/src/time/__secs_to_tm.c。
 * 关键技巧: 以 2000-03-01 (LEAPOCH) 为基准日，
 * 使闰年 2 月 29 日成为计算年的最后一天。
 */
static int secs_to_tm(long long t, struct tm *tm)
{
#define LEAPOCH (946684800LL + 86400LL * (31 + 29))
#define DAYS_PER_400Y (365 * 400 + 97)
#define DAYS_PER_100Y (365 * 100 + 24)
#define DAYS_PER_4Y   (365 * 4 + 1)

    long long days, secs, years;
    int remdays, remsecs, remyears;
    int qc_cycles, c_cycles, q_cycles;
    int months, wday, yday, leap;
    static const char days_in_month[] = {31,30,31,30,31,31,30,31,30,31,31,29};

    /* 溢出检测 */
    if (t < -67768100567755200LL || t > 67768036191676799LL)
        return -1;

    secs = t - LEAPOCH;
    days = secs / 86400;
    remsecs = (int)(secs % 86400);
    if (remsecs < 0) { remsecs += 86400; days--; }

    wday = (int)((3 + days) % 7);
    if (wday < 0) wday += 7;

    qc_cycles = (int)(days / DAYS_PER_400Y);
    remdays = (int)(days % DAYS_PER_400Y);
    if (remdays < 0) { remdays += DAYS_PER_400Y; qc_cycles--; }

    c_cycles = remdays / DAYS_PER_100Y;
    if (c_cycles == 4) c_cycles--;
    remdays -= c_cycles * DAYS_PER_100Y;

    q_cycles = remdays / DAYS_PER_4Y;
    if (q_cycles == 25) q_cycles--;
    remdays -= q_cycles * DAYS_PER_4Y;

    remyears = remdays / 365;
    if (remyears == 4) remyears--;
    remdays -= remyears * 365;

    leap = !remyears && (q_cycles || !c_cycles);
    yday = remdays + 31 + 28 + leap;
    if (yday >= 365 + leap) yday -= 365 + leap;

    years = remyears + 4LL * q_cycles + 100LL * c_cycles + 400LL * qc_cycles;

    for (months = 0; days_in_month[months] <= remdays; months++)
        remdays -= days_in_month[months];

    if (months >= 10) { months -= 12; years++; }

    if (years + 100 > 2147483647 || years + 100 < -2147483648LL)
        return -1;

    tm->tm_year = (int)(years + 100);
    tm->tm_mon  = months + 2;
    tm->tm_mday = remdays + 1;
    tm->tm_wday = wday;
    tm->tm_yday = yday;

    tm->tm_hour = remsecs / 3600;
    tm->tm_min  = remsecs / 60 % 60;
    tm->tm_sec  = remsecs % 60;

#undef LEAPOCH
#undef DAYS_PER_400Y
#undef DAYS_PER_100Y
#undef DAYS_PER_4Y
    return 0;
}

/* ================================================================
 * 系统调用包装
 * ================================================================ */

int clock_gettime(clockid_t clk_id, struct timespec *ts)
{
    long ret = __syscall(SYS_clock_gettime, (long)clk_id, (long)ts, 0);
    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }
    return 0;
}

int clock_settime(clockid_t clk_id, const struct timespec *ts)
{
    long ret = __syscall(SYS_clock_settime, (long)clk_id, (long)ts, 0);
    if (ret < 0) {
        errno = (int)(-ret);
        return -1;
    }
    return 0;
}

int gettimeofday(struct timeval *tv, void *tz)
{
    (void)tz;
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0)
        return -1;
    tv->tv_sec  = ts.tv_sec;
    tv->tv_usec = ts.tv_nsec / 1000;
    return 0;
}

int settimeofday(const struct timeval *tv, void *tz)
{
    (void)tz;
    struct timespec ts;
    ts.tv_sec  = tv->tv_sec;
    ts.tv_nsec = (long)tv->tv_usec * 1000;
    return clock_settime(CLOCK_REALTIME, &ts);
}

/* ================================================================
 * time / difftime
 * ================================================================ */

time_t time(time_t *t)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    if (t) *t = ts.tv_sec;
    return ts.tv_sec;
}

double difftime(time_t t1, time_t t0)
{
    return (double)(t1 - t0);
}

/* ================================================================
 * gmtime / gmtime_r
 * ================================================================ */

static struct tm gmtime_buf;

struct tm *gmtime(const time_t *tp)
{
    return gmtime_r(tp, &gmtime_buf);
}

struct tm *gmtime_r(const time_t *tp, struct tm *result)
{
    if (secs_to_tm((long long)*tp, result) < 0) {
        errno = 75; /* EOVERFLOW */
        return 0;
    }
    result->tm_isdst = 0;
    return result;
}

/* ================================================================
 * tzset — 时区初始化
 * ================================================================ */

/**
 * @brief 解析 TZ 环境变量
 *
 * 支持的 POSIX 格式:
 *   TZ=UTC-8        → UTC+8
 *   TZ=CST-8        → UTC+8 (China Standard Time)
 *   TZ=EST5EDT      → UTC-5, DST=EDT
 *   TZ=JST-9        → UTC+9 (Japan Standard Time)
 *
 * 偏移: +hh 或 -hh，可选 :mm
 */
/*
 * 默认时区偏移: 正值为东 (UTC+8 = 中国标准时间)
 * 可通过在编译时定义 TZ_DEFAULT_OFFSET 宏来覆盖。
 */
#ifndef TZ_DEFAULT_OFFSET
#define TZ_DEFAULT_OFFSET 8
#endif

void tzset(void)
{
    if (tz_initialized) return;
    tz_initialized = 1;

    /*
     * 嵌入式环境: 无 getenv() / environ 支持。
     * 始终使用编译时常量。未来添加 environ 支持后可解析 TZ 环境变量。
     */
    timezone = -TZ_DEFAULT_OFFSET * 3600L;
    tzname[0] = "UTC";
    tzname[1] = "";
    daylight = 0;
}

/* ================================================================
 * localtime / localtime_r
 * ================================================================ */

static struct tm localtime_buf;

struct tm *localtime(const time_t *tp)
{
    return localtime_r(tp, &localtime_buf);
}

struct tm *localtime_r(const time_t *tp, struct tm *result)
{
    tzset();
    long long t = (long long)*tp - (long long)timezone;
    if (secs_to_tm(t, result) < 0) {
        errno = 75; /* EOVERFLOW */
        return 0;
    }
    result->tm_isdst = 0;
    return result;
}

/* ================================================================
 * mktime / timegm
 * ================================================================ */

time_t mktime(struct tm *tm)
{
    tzset();
    long long t = tm_to_secs(tm);
    t += (long long)timezone; /* 本地时间 → UTC */

    struct tm normalized;
    if (secs_to_tm(t, &normalized) < 0) {
        errno = 75; /* EOVERFLOW */
        return -1;
    }

    *tm = normalized;
    tm->tm_isdst = 0;
    return (time_t)t;
}

time_t timegm(struct tm *tm)
{
    long long t = tm_to_secs(tm);
    struct tm normalized;
    if (secs_to_tm(t, &normalized) < 0) {
        errno = 75; /* EOVERFLOW */
        return -1;
    }
    *tm = normalized;
    tm->tm_isdst = 0;
    return (time_t)t;
}

/* ================================================================
 * asctime / asctime_r — 固定格式: "Wed Jun 30 21:49:08 2026\n"
 * ================================================================ */

static const char *const wday_abbr[] = {
    "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
};
static const char *const mon_abbr[] = {
    "Jan", "Feb", "Mar", "Apr", "May", "Jun",
    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
};

static char asctime_buf[26];

char *asctime(const struct tm *tm)
{
    return asctime_r(tm, asctime_buf);
}

char *asctime_r(const struct tm *tm, char *buf)
{
    snprintf(buf, 26, "%.3s %.3s%3d %02d:%02d:%02d %d\n",
             wday_abbr[tm->tm_wday % 7],
             mon_abbr[tm->tm_mon % 12],
             tm->tm_mday, tm->tm_hour,
             tm->tm_min, tm->tm_sec,
             1900 + tm->tm_year);
    return buf;
}

/* ================================================================
 * ctime / ctime_r
 * ================================================================ */

static char ctime_buf[26];

char *ctime(const time_t *tp)
{
    return ctime_r(tp, ctime_buf);
}

char *ctime_r(const time_t *tp, char *buf)
{
    struct tm tm;
    localtime_r(tp, &tm);
    return asctime_r(&tm, buf);
}

/* ================================================================
 * strftime — 简化版，支持常用格式
 * ================================================================ */

static const char *const wday_full[] = {
    "Sunday", "Monday", "Tuesday", "Wednesday",
    "Thursday", "Friday", "Saturday"
};
static const char *const mon_full[] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

size_t strftime(char *s, size_t max, const char *fmt, const struct tm *tm)
{
    size_t n = 0;
    char buf[32];
    const char *p;
    int len;

    if (!s || !max || !fmt || !tm) return 0;

    for (; *fmt && n + 1 < max; fmt++) {
        if (*fmt != '%') {
            s[n++] = *fmt;
            continue;
        }
        fmt++; /* 跳过 % */

        switch (*fmt) {
        case '\0':
            fmt--; /* 字符串结尾, 回退 */
            break;

        case 'Y': /* 年 (4位) */
            len = snprintf(buf, sizeof(buf), "%04d", 1900 + tm->tm_year);
            goto copy_buf;

        case 'y': /* 年 (2位) */
            len = snprintf(buf, sizeof(buf), "%02d", tm->tm_year % 100);
            goto copy_buf;

        case 'm': /* 月 (01-12) */
            len = snprintf(buf, sizeof(buf), "%02d", tm->tm_mon + 1);
            goto copy_buf;

        case 'd': /* 日 (01-31) */
            len = snprintf(buf, sizeof(buf), "%02d", tm->tm_mday);
            goto copy_buf;

        case 'H': /* 时 (00-23) */
            len = snprintf(buf, sizeof(buf), "%02d", tm->tm_hour);
            goto copy_buf;

        case 'I': /* 时 (01-12) */
            {
                int h12 = tm->tm_hour % 12;
                if (h12 == 0) h12 = 12;
                len = snprintf(buf, sizeof(buf), "%02d", h12);
            }
            goto copy_buf;

        case 'M': /* 分 (00-59) */
            len = snprintf(buf, sizeof(buf), "%02d", tm->tm_min);
            goto copy_buf;

        case 'S': /* 秒 (00-59) */
            len = snprintf(buf, sizeof(buf), "%02d", tm->tm_sec);
            goto copy_buf;

        case 'p': /* AM/PM */
            p = (tm->tm_hour >= 12) ? "PM" : "AM";
            len = 2;
            while (n < max - 1 && len-- > 0) s[n++] = *p++;
            continue;

        case 'a': /* 缩写星期 */
            p = wday_abbr[tm->tm_wday % 7];
            len = 3;
            while (n < max - 1 && len-- > 0) s[n++] = *p++;
            continue;

        case 'A': /* 全称星期 */
            p = wday_full[tm->tm_wday % 7];
            while (n < max - 1 && *p) s[n++] = *p++;
            continue;

        case 'b': /* 缩写月份 */
        case 'h':
            p = mon_abbr[tm->tm_mon % 12];
            len = 3;
            while (n < max - 1 && len-- > 0) s[n++] = *p++;
            continue;

        case 'B': /* 全称月份 */
            p = mon_full[tm->tm_mon % 12];
            while (n < max - 1 && *p) s[n++] = *p++;
            continue;

        case 'w': /* 星期 (0=Sun) */
            len = snprintf(buf, sizeof(buf), "%d", tm->tm_wday);
            goto copy_buf;

        case 'j': /* 年内天数 (001-366) */
            len = snprintf(buf, sizeof(buf), "%03d", tm->tm_yday + 1);
            goto copy_buf;

        case '%':
            s[n++] = '%';
            continue;

        default:
            /* 不支持的格式符: 原样输出 %x */
            if (n + 1 < max) s[n++] = '%';
            if (n + 1 < max) s[n++] = *fmt;
            continue;

copy_buf:
            if (len < 0) len = 0;
            for (int i = 0; i < len && n < max - 1; i++)
                s[n++] = buf[i];
            continue;
        }
    }

    s[n] = '\0';
    return n;
}
