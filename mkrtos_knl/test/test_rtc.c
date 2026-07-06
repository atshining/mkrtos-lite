/**
 * @file test_rtc.c
 * @brief RTC 子系统测试 — 字符设备注册、ioctl 时间读写、闹钟操作
 * @author ATShining (1358745329@qq.com)
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */

#include <test.h>
#include <rtc.h>
#include <chardev.h>
#include <err.h>
#include <string.h>

/* ================================================================
 * Mock RTC 设备 — 用于测试 chardev/ioctl 框架
 * ================================================================ */

static mk_rtc_time_t mock_time;

static int mock_open(void *priv, int flags)
{
    (void)priv; (void)flags;
    return 0;
}

static int mock_close(void *priv)
{
    (void)priv;
    return 0;
}

static int mock_read(void *priv, uint8_t *buf, size_t len, int flags)
{
    (void)priv; (void)buf; (void)len; (void)flags;
    return -ENOSYS;
}

static int mock_write(void *priv, const uint8_t *buf, size_t len, int flags)
{
    (void)priv; (void)buf; (void)len; (void)flags;
    return -ENOSYS;
}

static int mock_ioctl(void *priv, int cmd, void *arg)
{
    (void)priv;

    switch (cmd)
    {
    case MK_RTC_IOC_RD_TIME:
    {
        mk_rtc_time_t *t = (mk_rtc_time_t *)arg;
        if (!t) return -EINVAL;
        *t = mock_time;
        return 0;
    }
    case MK_RTC_IOC_SET_TIME:
    {
        const mk_rtc_time_t *t = (const mk_rtc_time_t *)arg;
        if (!t) return -EINVAL;
        mock_time = *t;
        return 0;
    }
    case MK_RTC_IOC_RD_ALARM:
    {
        mk_rtc_time_t *t = (mk_rtc_time_t *)arg;
        if (!t) return -EINVAL;
        memset(t, 0, sizeof(*t));
        t->tm_hour = 7;
        t->tm_min  = 30;
        return 0;
    }
    case MK_RTC_IOC_SET_ALARM:
        return 0;
    case MK_RTC_IOC_ALARM_ACK:
        return 0;
    default:
        return -ENOSYS;
    }
}

static const mk_chardev_ops_t mock_rtc_ops = {
    .open  = mock_open,
    .close = mock_close,
    .read  = mock_read,
    .write = mock_write,
    .ioctl = mock_ioctl,
};

static mk_chardev_t mock_rtc_dev = {
    .name = "mock_rtc",
    .priv = NULL,
    .ops  = &mock_rtc_ops,
};

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 测试 RTC 设备注册与查找
 */
static int test_rtc_register_find(void)
{
    int ret = mk_chardev_register(&mock_rtc_dev);
    TEST_ASSERT(ret == 0, "mk_chardev_register mock_rtc");

    mk_chardev_t *found = mk_chardev_find("mock_rtc");
    TEST_ASSERT(found == &mock_rtc_dev, "mk_chardev_find mock_rtc");

    /* 重复注册同名应失败 */
    mk_chardev_t dup = { .name = "mock_rtc", .ops = &mock_rtc_ops };
    ret = mk_chardev_register(&dup);
    TEST_ASSERT(ret != 0, "mk_chardev_register duplicate name should fail");

    return 0;
}

/**
 * @brief 测试 ioctl 时间读写
 */
static int test_rtc_ioctl_time(void)
{
    mk_rtc_time_t set_t, get_t;
    int ret;

    /* 设置时间 */
    memset(&set_t, 0, sizeof(set_t));
    set_t.tm_sec  = 30;
    set_t.tm_min  = 15;
    set_t.tm_hour = 14;
    set_t.tm_mday = 24;
    set_t.tm_mon  = 6;
    set_t.tm_year = 126; /* 2026 */
    set_t.tm_wday = 5;   /* Friday */

    ret = mk_chardev_ioctl(&mock_rtc_dev, MK_RTC_IOC_SET_TIME, &set_t);
    TEST_ASSERT(ret == 0, "MK_RTC_IOC_SET_TIME");

    /* 读回 */
    memset(&get_t, 0, sizeof(get_t));
    ret = mk_chardev_ioctl(&mock_rtc_dev, MK_RTC_IOC_RD_TIME, &get_t);
    TEST_ASSERT(ret == 0, "MK_RTC_IOC_RD_TIME");

    TEST_ASSERT(get_t.tm_sec  == 30,  "tm_sec");
    TEST_ASSERT(get_t.tm_min  == 15,  "tm_min");
    TEST_ASSERT(get_t.tm_hour == 14,  "tm_hour");
    TEST_ASSERT(get_t.tm_mday == 24,  "tm_mday");
    TEST_ASSERT(get_t.tm_mon  == 6,   "tm_mon");
    TEST_ASSERT(get_t.tm_year == 126, "tm_year");
    TEST_ASSERT(get_t.tm_wday == 5,   "tm_wday");

    return 0;
}

/**
 * @brief 测试时间字段验证
 */
static int test_rtc_time_validation(void)
{
    /* NULL 参数 */
    int ret = mk_chardev_ioctl(&mock_rtc_dev, MK_RTC_IOC_RD_TIME, NULL);
    TEST_ASSERT(ret != 0, "MK_RTC_IOC_RD_TIME(NULL) should fail");

    ret = mk_chardev_ioctl(&mock_rtc_dev, MK_RTC_IOC_SET_TIME, NULL);
    TEST_ASSERT(ret != 0, "MK_RTC_IOC_SET_TIME(NULL) should fail");

    /* NULL 设备 */
    ret = mk_chardev_ioctl(NULL, MK_RTC_IOC_RD_TIME, &mock_time);
    TEST_ASSERT(ret != 0, "mk_chardev_ioctl(NULL) should fail");

    /* 非法 cmd */
    ret = mk_chardev_ioctl(&mock_rtc_dev, 0xFF, &mock_time);
    TEST_ASSERT(ret != 0, "invalid ioctl cmd should fail");

    return 0;
}

/**
 * @brief 测试闹钟操作
 */
static int test_rtc_alarm(void)
{
    mk_rtc_time_t alarm;
    int ret;

    /* 设置闹钟 */
    memset(&alarm, 0, sizeof(alarm));
    alarm.tm_hour = 7;
    alarm.tm_min  = 30;
    ret = mk_chardev_ioctl(&mock_rtc_dev, MK_RTC_IOC_SET_ALARM, &alarm);
    TEST_ASSERT(ret == 0, "MK_RTC_IOC_SET_ALARM");

    /* 读取闹钟 */
    memset(&alarm, 0, sizeof(alarm));
    ret = mk_chardev_ioctl(&mock_rtc_dev, MK_RTC_IOC_RD_ALARM, &alarm);
    TEST_ASSERT(ret == 0, "MK_RTC_IOC_RD_ALARM");
    TEST_ASSERT(alarm.tm_hour == 7,  "alarm hour");
    TEST_ASSERT(alarm.tm_min  == 30, "alarm min");

    /* 清除闹钟 */
    ret = mk_chardev_ioctl(&mock_rtc_dev, MK_RTC_IOC_ALARM_ACK, NULL);
    TEST_ASSERT(ret == 0, "MK_RTC_IOC_ALARM_ACK");

    return 0;
}

static int test_rtc_teardown(void) {
    // 注销设备
    mk_chardev_unregister(&mock_rtc_dev);
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t rtc_tests[] = {
    {"rtc_register_find",     test_rtc_register_find},
    {"rtc_ioctl_time",        test_rtc_ioctl_time},
    {"rtc_time_validation",   test_rtc_time_validation},
    {"rtc_alarm",             test_rtc_alarm},
    {"rtc_teardown",          test_rtc_teardown},
};

test_suite_t rtc_test_suite = {
    .name  = "rtc",
    .tests = rtc_tests,
    .count = ARRARY_LEN(rtc_tests),
};
