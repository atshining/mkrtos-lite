/**
 * @file test_libc_stdio.c
 * @brief libc 格式化 I/O 测试 (printf/sprintf/snprintf/puts)
 *
 * 此 printf 实现支持浮点格式符 (%f/%e/%E)，不支持 long long (%lld)。
 * 支持: %d, %u, %x, %X, %o, %b, %c, %s, %p, %f, %e, %E, %%
 * printf 输出到 stdout (UART)，无法在测试中捕获；
 * 所以主要用 sprintf/snprintf 验证格式化精度。
 */

#include "test_fw.h"
#include <stdio.h>
#include <string.h>

#define BUF_SIZE 128

/* ================================================================
 * sprintf — 无限制格式化到缓冲区
 * ================================================================ */

static int test_sprintf_decimal(void)
{
    char buf[BUF_SIZE];
    memset(buf, 0, sizeof(buf));

    int ret = sprintf(buf, "num=%d", 42);
    TEST_ASSERT_EQ(ret, 6, "sprintf decimal ret");
    TEST_ASSERT_EQ(strcmp(buf, "num=42"), 0, "sprintf decimal content");

    ret = sprintf(buf, "%d", -123);
    TEST_ASSERT_EQ(ret, 4, "sprintf negative ret");
    TEST_ASSERT_EQ(strcmp(buf, "-123"), 0, "sprintf negative content");

    ret = sprintf(buf, "%d", 0);
    TEST_ASSERT_EQ(ret, 1, "sprintf zero ret");
    TEST_ASSERT_EQ(strcmp(buf, "0"), 0, "sprintf zero content");
    return 0;
}

static int test_sprintf_unsigned(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "%u", 12345U);
    TEST_ASSERT_EQ(ret, 5, "sprintf unsigned ret");
    TEST_ASSERT_EQ(strcmp(buf, "12345"), 0, "sprintf unsigned content");
    return 0;
}

static int test_sprintf_hex(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "%x", 255);
    TEST_ASSERT_EQ(ret, 2, "sprintf hex ret");
    TEST_ASSERT_EQ(strcmp(buf, "ff"), 0, "sprintf hex lowercase");

    ret = sprintf(buf, "%X", 255);
    TEST_ASSERT_EQ(strcmp(buf, "FF"), 0, "sprintf hex uppercase");

    ret = sprintf(buf, "0x%x", 0xDEAD);
    TEST_ASSERT_EQ(strcmp(buf, "0xdead"), 0, "sprintf hex with prefix");
    return 0;
}

static int test_sprintf_string(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "%s", "hello");
    TEST_ASSERT_EQ(ret, 5, "sprintf string ret");
    TEST_ASSERT_EQ(strcmp(buf, "hello"), 0, "sprintf string content");

    /* NULL 字符串应输出 "(null)" */
    ret = sprintf(buf, "%s", NULL);
    TEST_ASSERT_EQ(strcmp(buf, "(null)"), 0, "sprintf NULL string");
    return 0;
}

static int test_sprintf_char(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "%c", 'A');
    TEST_ASSERT_EQ(ret, 1, "sprintf char ret");
    TEST_ASSERT_EQ(buf[0], 'A', "sprintf char content");
    return 0;
}

static int test_sprintf_percent(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "100%%");
    TEST_ASSERT_EQ(ret, 4, "sprintf percent ret");
    TEST_ASSERT_EQ(strcmp(buf, "100%"), 0, "sprintf percent content");
    return 0;
}

static int test_sprintf_pointer(void)
{
    char buf[BUF_SIZE];
    void *ptr = (void *)0x12345678;

    int ret = sprintf(buf, "%p", ptr);
    /* 输出形如 0x12345678 */
    TEST_ASSERT(ret > 0, "sprintf pointer ret");
    TEST_ASSERT(strstr(buf, "0x") == buf, "sprintf pointer 0x prefix");
    TEST_ASSERT(buf[ret] == '\0', "sprintf pointer null terminated");
    return 0;
}

static int test_sprintf_long(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "%ld", 123456789L);
    TEST_ASSERT(ret > 0, "sprintf long ret");
    TEST_ASSERT_EQ(strcmp(buf, "123456789"), 0, "sprintf long content");
    return 0;
}

static int test_sprintf_width(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "%5d", 42);
    /* 右对齐: "   42" */
    TEST_ASSERT_EQ(ret, 5, "sprintf width ret");
    TEST_ASSERT_EQ(strcmp(buf, "   42"), 0, "sprintf width right-align");

    ret = sprintf(buf, "%-5d", 42);
    /* 左对齐: "42   " */
    TEST_ASSERT_EQ(strcmp(buf, "42   "), 0, "sprintf width left-align");

    ret = sprintf(buf, "%05d", 42);
    /* 零填充: "00042" */
    TEST_ASSERT_EQ(strcmp(buf, "00042"), 0, "sprintf zero pad");
    return 0;
}

static int test_sprintf_multiple(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "%s=%d, %s=%u", "a", -5, "b", 10);
    TEST_ASSERT_EQ(strcmp(buf, "a=-5, b=10"), 0, "sprintf multiple");
    TEST_ASSERT(ret > 0, "sprintf multiple ret");
    return 0;
}

/* ================================================================
 * snprintf — 有长度限制的格式化
 * ================================================================ */

static int test_snprintf_basic(void)
{
    char buf[16];
    memset(buf, '#', sizeof(buf));

    int ret = snprintf(buf, sizeof(buf), "hello world");
    /* 返回完整字符串长度 (如果缓冲区足够) */
    TEST_ASSERT_EQ(ret, 11, "snprintf return full len");
    /* 写入最多 sizeof(buf)-1 = 15 字符 + null */
    TEST_ASSERT_EQ(strcmp(buf, "hello world"), 0, "snprintf content");
    return 0;
}

static int test_snprintf_truncation(void)
{
    char buf[6];
    memset(buf, '#', sizeof(buf));

    int ret = snprintf(buf, sizeof(buf), "hello world");
    /* 此实现返回实际写入的字节数 (非标准 C 的全长) */
    TEST_ASSERT_EQ(ret, 5, "snprintf truncated return written len");
    TEST_ASSERT_EQ(buf[5], '\0', "snprintf null terminated");
    TEST_ASSERT_EQ(strncmp(buf, "hello", 5), 0, "snprintf truncated content");
    return 0;
}

static int test_snprintf_size_1(void)
{
    char buf[1];
    buf[0] = '#';

    int ret = snprintf(buf, 1, "hello");
    /* size=1 时无空间写入，返回 0 */
    TEST_ASSERT_EQ(ret, 0, "snprintf size 1 return 0");
    TEST_ASSERT_EQ(buf[0], '\0', "snprintf size 1 null only");
    return 0;
}

static int test_snprintf_size_0(void)
{
    /* size=0 或 buf=NULL 时提前返回 0 */
    int ret = snprintf(NULL, 0, "hello");
    TEST_ASSERT_EQ(ret, 0, "snprintf NULL buffer size 0 return 0");
    return 0;
}

static int test_snprintf_null_buf(void)
{
    /* snprintf(buf=0, size=0, ...) — 提前返回 0 */
    int ret = snprintf(NULL, 0, "test %d", 42);
    TEST_ASSERT_EQ(ret, 0, "snprintf null buf returns 0");
    return 0;
}

/* ================================================================
 * printf — 输出到 stdout (通过 write)
 * ================================================================ */

/**
 * printf 输出到 UART，无法在测试中捕获内容。
 * 仅测试返回值合理且不崩溃。
 */
static int test_printf_basic(void)
{
    int ret = printf("printf test: %d, %s\n", 42, "hello");
    /* 返回值 >= 预期字符串长度 */
    TEST_ASSERT_FMT(ret >= 20, "printf basic ret>=20: got %d", ret);
    return 0;
}

static int test_printf_empty(void)
{
    int ret = printf("");
    TEST_ASSERT_EQ(ret, 0, "printf empty ret");
    return 0;
}

/* ================================================================
 * puts
 * ================================================================ */

static int test_puts_basic(void)
{
    int ret = puts("puts test");
    /* 返回 strlen(s) + 1 (不含 \r) */
    TEST_ASSERT_FMT(ret == 10, "puts ret: got %d", ret);
    return 0;
}

static int test_puts_null(void)
{
    int ret = puts(NULL);
    TEST_ASSERT_EQ(ret, 0, "puts NULL returns 0");
    return 0;
}

/* ================================================================
 * sprintf — 浮点格式化 %f / %e
 * ================================================================ */

static int test_sprintf_float_basic(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "%.4f", 3.14159);
    TEST_ASSERT_EQ(strcmp(buf, "3.1416"), 0, "sprintf float pi %.4f");

    ret = sprintf(buf, "%.1f", 2.71828);
    TEST_ASSERT_EQ(strcmp(buf, "2.7"), 0, "sprintf float e %.1f");

    ret = sprintf(buf, "%.0f", 1.5);
    TEST_ASSERT_EQ(strcmp(buf, "2"), 0, "sprintf float round up %.0f");

    return 0;
}

static int test_sprintf_float_precision(void)
{
    char buf[BUF_SIZE];

    /* 默认 6 位小数 */
    int ret = sprintf(buf, "%f", 1.0);
    TEST_ASSERT_EQ(strcmp(buf, "1.000000"), 0, "sprintf %f default precision");

    ret = sprintf(buf, "%.6f", 0.0);
    TEST_ASSERT_EQ(strcmp(buf, "0.000000"), 0, "sprintf zero %.6f");

    ret = sprintf(buf, "%.2f", 0.005);
    TEST_ASSERT_EQ(strcmp(buf, "0.01"), 0, "sprintf float round 0.005");

    return 0;
}

static int test_sprintf_float_negative(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "%.2f", -42.5);
    TEST_ASSERT_EQ(strcmp(buf, "-42.50"), 0, "sprintf float negative");

    ret = sprintf(buf, "%.2f", -0.001);
    TEST_ASSERT_EQ(strcmp(buf, "-0.00"), 0, "sprintf float negative small");

    return 0;
}

static int test_sprintf_float_large(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "%.1f", 123456.7);
    TEST_ASSERT_EQ(strcmp(buf, "123456.7"), 0, "sprintf float large");

    return 0;
}

static int test_sprintf_scientific(void)
{
    char buf[BUF_SIZE];

    int ret = sprintf(buf, "%.4e", 3.14159);
    TEST_ASSERT_EQ(strcmp(buf, "3.1416e+00"), 0, "sprintf %e pi");

    ret = sprintf(buf, "%.4e", 299792458.0);
    TEST_ASSERT_EQ(strcmp(buf, "2.9979e+08"), 0, "sprintf %e large");

    return 0;
}

/**
 * 验证 printf 在只有一个命名参数（fmt）时，variadic double 的对齐问题已修复。
 *
 * printf(fmt, double) 中 variadic double 位于 r1:r2（偏移 4），
 * 若直接使用 va_arg(double) 会因 8 字节对齐从偏移 8 读取（跳过 4 字节）。
 * 修复方案：xvfprintf 中用 union { double d; unsigned int w[2]; } 分两次
 * va_arg(unsigned int) 读取，避免对齐跳字节。
 *
 * 此测试同时验证 printf 返回值和 snprintf 返回值一致
 * （两者共用 xvfprintf 格式化引擎）。
 */
static int test_printf_float(void)
{
    char buf[BUF_SIZE];
    int snprintf_ret, printf_ret;

    /*
     * 场景 1: 多参数 — sprintf 天然对齐，验证引擎一致性
     */
    snprintf_ret = snprintf(buf, sizeof(buf),
        "printf float: %.2f, %.4f\n", 3.14, 1.6180);
    printf_ret = printf("printf float: %.2f, %.4f\n", 3.14, 1.6180);

    TEST_ASSERT_FMT(printf_ret == snprintf_ret,
        "printf float ret == snprintf ret: snprintf=%d, printf=%d",
        snprintf_ret, printf_ret);
    /* 验证 snprintf 输出内容 */
    TEST_ASSERT_FMT(strstr(buf, "3.14") != NULL,
        "snprintf float content contains 3.14: got '%s'", buf);
    TEST_ASSERT_FMT(strstr(buf, "1.6180") != NULL,
        "snprintf float content contains 1.6180: got '%s'", buf);

    /*
     * 场景 2: 仅一个命名参数 — 复现 alignment bug 的条件
     * printf("%.4f", 3.14159) → variadic double 在 r1:r2（偏移 4）
     */
    snprintf_ret = snprintf(buf, sizeof(buf), "%.4f", 3.14159);
    printf_ret = printf("%.4f", 3.14159);

    TEST_ASSERT_FMT(printf_ret == snprintf_ret,
        "printf single-named-param ret match: snprintf=%d, printf=%d",
        snprintf_ret, printf_ret);
    TEST_ASSERT_EQ(strcmp(buf, "3.1416"), 0,
        "snprintf single-named-param content");

    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static const test_case_t tests_libc_stdio[] = {
    /* sprintf */
    TEST_CASE(test_sprintf_decimal),
    TEST_CASE(test_sprintf_unsigned),
    TEST_CASE(test_sprintf_hex),
    TEST_CASE(test_sprintf_string),
    TEST_CASE(test_sprintf_char),
    TEST_CASE(test_sprintf_percent),
    TEST_CASE(test_sprintf_pointer),
    TEST_CASE(test_sprintf_long),
    TEST_CASE(test_sprintf_width),
    TEST_CASE(test_sprintf_multiple),
    /* snprintf */
    TEST_CASE(test_snprintf_basic),
    TEST_CASE(test_snprintf_truncation),
    TEST_CASE(test_snprintf_size_1),
    TEST_CASE(test_snprintf_size_0),
    TEST_CASE(test_snprintf_null_buf),
    /* printf (不崩溃+返回值检查) */
    TEST_CASE(test_printf_basic),
    TEST_CASE(test_printf_empty),
    /* sprintf %f/%e 浮点 */
    TEST_CASE(test_sprintf_float_basic),
    TEST_CASE(test_sprintf_float_precision),
    TEST_CASE(test_sprintf_float_negative),
    TEST_CASE(test_sprintf_float_large),
    TEST_CASE(test_sprintf_scientific),
    /* printf %f 浮点 */
    TEST_CASE(test_printf_float),
    /* puts */
    TEST_CASE(test_puts_basic),
    TEST_CASE(test_puts_null),
};

const test_suite_t g_suite_libc_stdio = {
    .name  = "libc: Stdio",
    .tests = tests_libc_stdio,
    .count = sizeof(tests_libc_stdio) / sizeof(tests_libc_stdio[0]),
};
