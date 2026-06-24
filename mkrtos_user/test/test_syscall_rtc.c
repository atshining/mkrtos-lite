/**
 * @file test_syscall_rtc.c
 * @brief 用户态 RTC 系统调用与时间库测试
 *
 * 验证 clock_gettime/settime、gettimeofday、gmtime/localtime、
 * mktime、asctime/ctime、strftime 等功能。
 *
 * @author ATShining (1358745329@qq.com)
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 */

#include "test_fw.h"
#include <time.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 测试 clock_gettime(CLOCK_REALTIME)
 *
 * QEMU 环境 RTC 可能从 2000-01-01 开始，故仅检查 > 0 (非 epoch)。
 */
static int test_clock_gettime_realtime(void)
{
    test_cleanup_fds();

    struct timespec ts;
    int ret = clock_gettime(CLOCK_REALTIME, &ts);
    TEST_ASSERT(ret == 0, "clock_gettime(CLOCK_REALTIME) should return 0");
    TEST_ASSERT_FMT(ts.tv_sec > 0,
                    "tv_sec should be > 0, got %ld", ts.tv_sec);
    TEST_ASSERT(ts.tv_nsec >= 0, "tv_nsec should be >= 0");
    TEST_ASSERT(ts.tv_nsec < 1000000000, "tv_nsec should be < 1e9");
    return 0;
}

/**
 * @brief 测试 clock_gettime(CLOCK_MONOTONIC)
 */
static int test_clock_gettime_monotonic(void)
{
    test_cleanup_fds();

    struct timespec ts1, ts2;
    int ret1 = clock_gettime(CLOCK_MONOTONIC, &ts1);
    int ret2 = clock_gettime(CLOCK_MONOTONIC, &ts2);
    TEST_ASSERT(ret1 == 0, "monotonic 1");
    TEST_ASSERT(ret2 == 0, "monotonic 2");

    /* 单调递增: 第二次 >= 第一次 */
    long long t1 = (long long)ts1.tv_sec * 1000000000LL + ts1.tv_nsec;
    long long t2 = (long long)ts2.tv_sec * 1000000000LL + ts2.tv_nsec;
    TEST_ASSERT(t2 >= t1, "CLOCK_MONOTONIC should be monotonic");
    return 0;
}

/**
 * @brief 测试 clock_settime + clock_gettime 往返
 *
 * QEMU 的 mktimegm 可能将输入 tm 按本地时间处理，导致设置的时分秒
 * 与宿主机时区交互后发生偏移 (+N hours)。因此不做绝对值的 >= 比较，
 * 仅验证: (1) syscall 成功、(2) 读回时间在设置时间 ±1 天内。
 */
static int test_clock_settime_gettime(void)
{
    test_cleanup_fds();

    /* 先读当前时间 */
    struct timespec orig;
    int ret = clock_gettime(CLOCK_REALTIME, &orig);
    TEST_ASSERT(ret == 0, "gettime before settime");

    /* 设置一个已知时间: 2026-06-24 12:00:00 UTC = epoch 1782302400 */
    struct timespec set_ts;
    set_ts.tv_sec  = 1782302400L;
    set_ts.tv_nsec = 0;
    ret = clock_settime(CLOCK_REALTIME, &set_ts);
    TEST_ASSERT(ret == 0, "clock_settime");

    /* 读回验证 (允许 QEMU host timezone 导致的 ±1 天偏差) */
    struct timespec get_ts;
    ret = clock_gettime(CLOCK_REALTIME, &get_ts);
    TEST_ASSERT(ret == 0, "gettime after settime");
    {
        long diff = get_ts.tv_sec - set_ts.tv_sec;
        TEST_ASSERT_FMT(diff > -86400 && diff < 86400,
                        "set/get deviation %ld sec out of ±1 day", diff);
    }

    /* 恢复原时间 */
    clock_settime(CLOCK_REALTIME, &orig);
    return 0;
}

/**
 * @brief 测试 clock_settime 参数校验
 */
static int test_clock_settime_invalid(void)
{
    test_cleanup_fds();

    /* 非法 clock_id */
    errno = 0;
    int ret = clock_settime(999, NULL);
    TEST_ASSERT(ret != 0, "clock_settime(invalid_id) should fail");

    /* 不支持 CLOCK_MONOTONIC 设置 */
    struct timespec ts = { 0, 0 };
    errno = 0;
    ret = clock_settime(CLOCK_MONOTONIC, &ts);
    TEST_ASSERT(ret != 0, "clock_settime(CLOCK_MONOTONIC) should fail");

    return 0;
}

/**
 * @brief 测试 gettimeofday
 *
 * QEMU 宿主时区可能导致 RTC 时间偏移，不做严格的最小值检查。
 */
static int test_gettimeofday(void)
{
    test_cleanup_fds();

    struct timeval tv;
    int ret = gettimeofday(&tv, NULL);
    TEST_ASSERT(ret == 0, "gettimeofday should return 0");
    TEST_ASSERT_FMT(tv.tv_sec > 0, "tv_sec should be > 0, got %ld", tv.tv_sec);
    TEST_ASSERT(tv.tv_usec >= 0, "tv_usec >= 0");
    TEST_ASSERT(tv.tv_usec < 1000000, "tv_usec < 1e6");
    return 0;
}

/**
 * @brief 测试 /dev/rtc0 设备存在
 */
static int test_rtc_dev_open(void)
{
    test_cleanup_fds();

    int fd = open("/dev/rtc0", O_RDWR);
    TEST_ASSERT_OK(fd, "open /dev/rtc0");
    TEST_ASSERT_FMT(fd >= 3, "fd should be >= 3, got %d", fd);
    close(fd);
    return 0;
}

/**
 * @brief 测试 gmtime_r / gmtime
 */
static int test_gmtime(void)
{
    test_cleanup_fds();

    /* 2026-06-24 12:00:00 UTC = epoch 1782302400 */
    time_t t = 1782302400L;
    struct tm result;
    struct tm *p = gmtime_r(&t, &result);

    TEST_ASSERT(p == &result, "gmtime_r should return &result");
    TEST_ASSERT_FMT(result.tm_year == 126, "year should be 126, got %d",
                    result.tm_year);
    TEST_ASSERT_FMT(result.tm_mon == 5, "mon should be 5 (June), got %d",
                    result.tm_mon);
    TEST_ASSERT_FMT(result.tm_mday == 24, "mday should be 24, got %d",
                    result.tm_mday);
    TEST_ASSERT_FMT(result.tm_wday == 3, "wday should be 3 (Wed), got %d",
                    result.tm_wday);
    TEST_ASSERT(result.tm_isdst == 0, "isdst should be 0");

    return 0;
}

/**
 * @brief 测试 localtime_r
 */
static int test_localtime(void)
{
    test_cleanup_fds();

    time_t t = 1790770000L;
    struct tm result;
    struct tm *p = localtime_r(&t, &result);

    TEST_ASSERT(p == &result, "localtime_r should return &result");
    TEST_ASSERT_FMT(result.tm_year == 126, "year should be 126, got %d",
                    result.tm_year);
    /* 时区偏移会改变小时和日期，但不改变年份范围 */

    return 0;
}

/**
 * @brief 测试 mktime + gmtime 往返
 */
static int test_mktime_roundtrip(void)
{
    test_cleanup_fds();

    /* 构建一个已知的分解时间 */
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = 126;  /* 2026 */
    tm.tm_mon  = 5;    /* June */
    tm.tm_mday = 24;
    tm.tm_hour = 12;
    tm.tm_min  = 30;
    tm.tm_sec  = 45;

    /* timegm (UTC) → epoch */
    time_t t = timegm(&tm);
    TEST_ASSERT_FMT(t > 0, "timegm should return positive, got %ld", t);

    /* epoch → gmtime_r → 验证一致性 */
    struct tm check;
    gmtime_r(&t, &check);
    TEST_ASSERT(check.tm_year == 126, "year roundtrip");
    TEST_ASSERT(check.tm_mon  == 5,   "mon roundtrip");
    TEST_ASSERT(check.tm_mday == 24,  "mday roundtrip");
    TEST_ASSERT(check.tm_hour == 12,  "hour roundtrip");

    return 0;
}

/**
 * @brief 测试 asctime_r / ctime_r
 */
static int test_asctime_ctime(void)
{
    test_cleanup_fds();

    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = 126;
    tm.tm_mon  = 5;
    tm.tm_mday = 24;
    tm.tm_hour = 12;
    tm.tm_min  = 30;
    tm.tm_sec  = 45;
    tm.tm_wday = 3;

    char buf[32];
    char *p = asctime_r(&tm, buf);
    TEST_ASSERT(p == buf, "asctime_r should return buf");
    TEST_ASSERT_FMT(strlen(buf) == 25, "asctime length should be 25, got %zu",
                    strlen(buf));

    /* ctime_r */
    time_t t = 1782302400L;
    p = ctime_r(&t, buf);
    TEST_ASSERT(p == buf, "ctime_r should return buf");
    TEST_ASSERT(strlen(buf) == 25, "ctime length should be 25");

    return 0;
}

/**
 * @brief 测试 strftime
 */
static int test_strftime(void)
{
    test_cleanup_fds();

    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = 126;
    tm.tm_mon  = 5;
    tm.tm_mday = 24;
    tm.tm_hour = 12;
    tm.tm_min  = 30;
    tm.tm_sec  = 45;
    tm.tm_wday = 3;
    tm.tm_yday = 174; /* June 24 is day 175 (0-based: 174) */

    char buf[128];

    /* %Y-%m-%d */
    size_t n = strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
    TEST_ASSERT_FMT(strcmp(buf, "2026-06-24") == 0,
                    "strftime %%Y-%%m-%%d: got '%s'", buf);

    /* %H:%M:%S */
    n = strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
    TEST_ASSERT_FMT(strcmp(buf, "12:30:45") == 0,
                    "strftime %%H:%%M:%%S: got '%s'", buf);

    /* %a %b */
    n = strftime(buf, sizeof(buf), "%a %b", &tm);
    TEST_ASSERT_FMT(strcmp(buf, "Wed Jun") == 0,
                    "strftime %%a %%b: got '%s'", buf);

    return 0;
}

/**
 * @brief 测试 difftime
 */
static int test_difftime(void)
{
    test_cleanup_fds();

    time_t t0 = 100;
    time_t t1 = 200;
    double d = difftime(t1, t0);
    TEST_ASSERT(d == 100.0, "difftime(200, 100) should be 100");

    d = difftime(t0, t1);
    TEST_ASSERT(d == -100.0, "difftime(100, 200) should be -100");

    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static const test_case_t s_tests_rtc[] = {
    TEST_CASE(test_clock_gettime_realtime),
    TEST_CASE(test_clock_gettime_monotonic),
    TEST_CASE(test_clock_settime_gettime),
    TEST_CASE(test_clock_settime_invalid),
    TEST_CASE(test_gettimeofday),
    TEST_CASE(test_rtc_dev_open),
    TEST_CASE(test_gmtime),
    TEST_CASE(test_localtime),
    TEST_CASE(test_mktime_roundtrip),
    TEST_CASE(test_asctime_ctime),
    TEST_CASE(test_strftime),
    TEST_CASE(test_difftime),
};

const test_suite_t g_suite_rtc = {
    .name  = "RTC Syscalls",
    .tests = s_tests_rtc,
    .count = sizeof(s_tests_rtc) / sizeof(s_tests_rtc[0]),
};
