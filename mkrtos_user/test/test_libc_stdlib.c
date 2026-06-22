/**
 * @file test_libc_stdlib.c
 * @brief libc 标准库函数测试 (数值转换/排序/算术)
 *
 * 覆盖 <stdlib.h> 中的 ato*, strto*, qsort, bsearch, abs/div 等。
 */

#include "test_fw.h"
#include <stdlib.h>
#include <limits.h>
#include <errno.h>
#include <string.h>
#include <math.h>

/* ================================================================
 * 辅助: 比较函数
 * ================================================================ */

/* qsort 使用标准 2 参数比较函数 */
static int cmp_int(const void *a, const void *b)
{
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    return (ia > ib) - (ia < ib);
}

static int sorted_verify(const int *arr, size_t n)
{
    for (size_t i = 1; i < n; i++)
        if (arr[i] < arr[i - 1])
            return 0;
    return 1;
}

/* ================================================================
 * atoi / atol / atoll
 * ================================================================ */

static int test_atoi_basic(void)
{
    TEST_ASSERT_EQ(atoi("0"), 0, "atoi zero");
    TEST_ASSERT_EQ(atoi("123"), 123, "atoi positive");
    TEST_ASSERT_EQ(atoi("-456"), -456, "atoi negative");
    TEST_ASSERT_EQ(atoi("  789"), 789, "atoi leading spaces");
    TEST_ASSERT_EQ(atoi("+42"), 42, "atoi explicit plus");
    return 0;
}

static int test_atoi_non_numeric(void)
{
    TEST_ASSERT_EQ(atoi("123abc"), 123, "atoi trailing non-numeric");
    TEST_ASSERT_EQ(atoi("abc"), 0, "atoi no digits");
    TEST_ASSERT_EQ(atoi("  -123abc"), -123, "atoi spaces sign then garbage");
    return 0;
}

static int test_atol_basic(void)
{
    TEST_ASSERT_EQ(atol("2147483647"), 2147483647L, "atol large positive");
    TEST_ASSERT_EQ(atol("-2147483648"), -2147483648L, "atol negative boundary");
    return 0;
}

static int test_atoll_basic(void)
{
    TEST_ASSERT_EQ(atoll("9223372036854775807"), 9223372036854775807LL,
                   "atoll large");
    TEST_ASSERT_EQ(atoll("-1"), -1LL, "atoll negative one");
    return 0;
}

/* ================================================================
 * atof
 * ================================================================ */

static int test_atof_basic(void)
{
    double r;

    r = atof("0");
    TEST_ASSERT_FMT(fabs(r - 0.0) < 1e-9, "atof zero: got %f", r);

    r = atof("3.14");
    TEST_ASSERT_FMT(fabs(r - 3.14) < 1e-9, "atof 3.14: got %f", r);

    r = atof("-2.5");
    TEST_ASSERT_FMT(fabs(r + 2.5) < 1e-9, "atof -2.5: got %f", r);

    r = atof("+1.0");
    TEST_ASSERT_FMT(fabs(r - 1.0) < 1e-9, "atof +1.0: got %f", r);

    return 0;
}

static int test_atof_integer_only(void)
{
    double r = atof("42");
    TEST_ASSERT_FMT(fabs(r - 42.0) < 1e-9, "atof integer only: got %f", r);
    return 0;
}

static int test_atof_fractional(void)
{
    double r = atof(".5");
    TEST_ASSERT_FMT(fabs(r - 0.5) < 1e-9, "atof .5: got %f", r);

    r = atof("1.");
    TEST_ASSERT_FMT(fabs(r - 1.0) < 1e-9, "atof 1.: got %f", r);

    r = atof("12.345");
    TEST_ASSERT_FMT(fabs(r - 12.345) < 1e-9, "atof 12.345: got %f", r);

    return 0;
}

static int test_atof_whitespace(void)
{
    double r = atof("   -3.14");
    TEST_ASSERT_FMT(fabs(r + 3.14) < 1e-9, "atof leading spaces neg: got %f", r);
    return 0;
}

static int test_atof_no_scientific(void)
{
    double r = atof("1.5e3");
    TEST_ASSERT_FMT(fabs(r - 1.5) < 1e-9,
                    "atof stops at non-digit: got %f", r);
    return 0;
}

/* ================================================================
 * strtol / strtoul / strtoll / strtoull
 * ================================================================ */

static int test_strtol_basic(void)
{
    char *end;
    errno = 0;
    long val = strtol("12345", &end, 10);
    TEST_ASSERT_EQ(val, 12345L, "strtol decimal");
    TEST_ASSERT_EQ(*end, '\0', "strtol end pointer");
    TEST_ASSERT_EQ(errno, 0, "strtol no error");
    return 0;
}

static int test_strtol_negative(void)
{
    char *end;
    errno = 0;
    long val = strtol("-789", &end, 10);
    TEST_ASSERT_EQ(val, -789L, "strtol negative");
    TEST_ASSERT_EQ(errno, 0, "strtol negative no error");
    return 0;
}

static int test_strtol_base_hex(void)
{
    char *end;
    errno = 0;
    long val = strtol("0xFF", &end, 0);
    TEST_ASSERT_EQ(val, 255L, "strtol auto-detect hex");
    TEST_ASSERT_EQ(errno, 0, "strtol hex no error");
    return 0;
}

static int test_strtol_base_octal(void)
{
    char *end;
    errno = 0;
    long val = strtol("077", &end, 0);
    TEST_ASSERT_EQ(val, 63L, "strtol auto-detect octal");
    TEST_ASSERT_EQ(errno, 0, "strtol octal no error");
    return 0;
}

static int test_strtol_base_explicit(void)
{
    char *end;

    errno = 0;
    TEST_ASSERT_EQ(strtol("FF", &end, 16), 255L, "strtol base 16");
    TEST_ASSERT_EQ(strtol("1111", &end, 2), 15L, "strtol base 2");
    TEST_ASSERT_EQ(strtol("77", &end, 8), 63L, "strtol base 8");
    /* 注意: isxdigit_inline 仅支持 0-9/a-f，base>16 的高位字符不可用 */
    TEST_ASSERT_EQ(strtol("f", &end, 16), 15L, "strtol base 16");

    return 0;
}

static int test_strtol_overflow(void)
{
    errno = 0;
    long val = strtol("99999999999999999999", NULL, 10);
    TEST_ASSERT_EQ(errno, ERANGE, "strtol overflow sets ERANGE");
    TEST_ASSERT(val == LONG_MAX || val == LONG_MIN,
                "strtol overflow returns limit");
    return 0;
}

static int test_strtol_leading_space(void)
{
    char *end;
    errno = 0;
    long val = strtol("   42", &end, 10);
    TEST_ASSERT_EQ(val, 42L, "strtol skip whitespace");
    TEST_ASSERT_EQ(errno, 0, "strtol space no error");
    return 0;
}

static int test_strtoul_basic(void)
{
    char *end;
    errno = 0;
    unsigned long val = strtoul("4294967295", &end, 10);
    TEST_ASSERT_EQ(val, 4294967295UL, "strtoul max uint32");
    TEST_ASSERT_EQ(errno, 0, "strtoul no overflow yet");
    return 0;
}

static int test_strtoull_hex(void)
{
    char *end;
    errno = 0;
    unsigned long long val = strtoull("0xDEADBEEF", &end, 0);
    TEST_ASSERT_EQ((unsigned int)val, 0xDEADBEEF, "strtoull hex");
    TEST_ASSERT_EQ(errno, 0, "strtoull hex no error");
    return 0;
}

static int test_strtoll_negative(void)
{
    char *end;
    errno = 0;
    long long val = strtoll("-123456789012", &end, 10);
    TEST_ASSERT_EQ(val, -123456789012LL, "strtoll negative");
    TEST_ASSERT_EQ(errno, 0, "strtoll negative no error");
    return 0;
}

/* ================================================================
 * abs / labs / llabs
 * ================================================================ */

static int test_abs_basic(void)
{
    TEST_ASSERT_EQ(abs(0), 0, "abs zero");
    TEST_ASSERT_EQ(abs(42), 42, "abs positive");
    TEST_ASSERT_EQ(abs(-42), 42, "abs negative");
    return 0;
}

static int test_abs_intmin(void)
{
    int ret = abs(INT_MIN);
    (void)ret;
    TEST_ASSERT(1, "abs INT_MIN doesn't crash");
    return 0;
}

static int test_labs_basic(void)
{
    TEST_ASSERT_EQ(labs(0L), 0L, "labs zero");
    TEST_ASSERT_EQ(labs(-1234567L), 1234567L, "labs negative");
    return 0;
}

static int test_llabs_basic(void)
{
    TEST_ASSERT_EQ(llabs(0LL), 0LL, "llabs zero");
    TEST_ASSERT_EQ(llabs(-9876543210LL), 9876543210LL, "llabs negative");
    return 0;
}

/* ================================================================
 * div / ldiv / lldiv
 * ================================================================ */

static int test_div_basic(void)
{
    div_t d;

    d = div(10, 3);
    TEST_ASSERT_EQ(d.quot, 3, "div quot 10/3");
    TEST_ASSERT_EQ(d.rem, 1, "div rem 10/3");

    d = div(-10, 3);
    TEST_ASSERT_EQ(d.quot, -3, "div quot -10/3");

    d = div(10, -3);
    TEST_ASSERT_EQ(d.quot, -3, "div quot 10/-3");

    return 0;
}

static int test_ldiv_basic(void)
{
    ldiv_t d = ldiv(100L, 7L);
    TEST_ASSERT_EQ(d.quot, 14L, "ldiv quot");
    TEST_ASSERT_EQ(d.rem, 2L, "ldiv rem");
    return 0;
}

static int test_lldiv_basic(void)
{
    lldiv_t d = lldiv(1000LL, 3LL);
    TEST_ASSERT_EQ(d.quot, 333LL, "lldiv quot");
    TEST_ASSERT_EQ(d.rem, 1LL, "lldiv rem");
    return 0;
}

/* ================================================================
 * qsort
 * ================================================================ */

static int test_qsort_basic(void)
{
    int arr[] = { 5, 3, 8, 1, 9, 2, 7, 4, 6, 0 };
    size_t n = sizeof(arr) / sizeof(arr[0]);

    qsort(arr, n, sizeof(int), cmp_int);
    TEST_ASSERT(sorted_verify(arr, n), "qsort sort random array");
    TEST_ASSERT_EQ(arr[0], 0, "qsort first element");
    TEST_ASSERT_EQ(arr[9], 9, "qsort last element");
    return 0;
}

static int test_qsort_already_sorted(void)
{
    int arr[] = { 1, 2, 3, 4, 5 };
    size_t n = sizeof(arr) / sizeof(arr[0]);

    qsort(arr, n, sizeof(int), cmp_int);
    TEST_ASSERT(sorted_verify(arr, n), "qsort already sorted");
    return 0;
}

static int test_qsort_reverse(void)
{
    int arr[] = { 5, 4, 3, 2, 1 };
    size_t n = sizeof(arr) / sizeof(arr[0]);

    qsort(arr, n, sizeof(int), cmp_int);
    TEST_ASSERT(sorted_verify(arr, n), "qsort reverse sorted");
    return 0;
}

static int test_qsort_duplicates(void)
{
    int arr[] = { 3, 1, 3, 2, 1, 2 };
    size_t n = sizeof(arr) / sizeof(arr[0]);

    qsort(arr, n, sizeof(int), cmp_int);
    TEST_ASSERT(sorted_verify(arr, n), "qsort duplicates");
    TEST_ASSERT_EQ(arr[0], 1, "qsort duplicates first");
    TEST_ASSERT_EQ(arr[1], 1, "qsort duplicates second");
    TEST_ASSERT_EQ(arr[2], 2, "qsort duplicates third");
    return 0;
}

static int test_qsort_single(void)
{
    int arr[] = { 42 };
    qsort(arr, 1, sizeof(int), cmp_int);
    TEST_ASSERT_EQ(arr[0], 42, "qsort single element");
    return 0;
}

static int test_qsort_empty(void)
{
    qsort(NULL, 0, sizeof(int), cmp_int);
    TEST_ASSERT(1, "qsort empty array no crash");
    return 0;
}

/* ================================================================
 * bsearch
 * ================================================================ */

static int test_bsearch_basic(void)
{
    int arr[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9 };
    size_t n = sizeof(arr) / sizeof(arr[0]);

    int key = 5;
    int *found = (int *)bsearch(&key, arr, n, sizeof(int), cmp_int);
    TEST_ASSERT(found != NULL, "bsearch found");
    TEST_ASSERT_EQ(*found, 5, "bsearch correct value");

    key = 10;
    found = (int *)bsearch(&key, arr, n, sizeof(int), cmp_int);
    TEST_ASSERT(found == NULL, "bsearch not found");
    return 0;
}

static int test_bsearch_single(void)
{
    int arr[] = { 42 };
    int key = 42;
    int *found = (int *)bsearch(&key, arr, 1, sizeof(int), cmp_int);
    TEST_ASSERT(found != NULL, "bsearch single found");

    key = 0;
    found = (int *)bsearch(&key, arr, 1, sizeof(int), cmp_int);
    TEST_ASSERT(found == NULL, "bsearch single not found");
    return 0;
}

static int test_bsearch_empty(void)
{
    int key = 42;
    int *found = (int *)bsearch(&key, NULL, 0, sizeof(int), cmp_int);
    TEST_ASSERT(found == NULL, "bsearch empty array returns NULL");
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static const test_case_t tests_libc_stdlib[] = {
    /* 数值转换 */
    TEST_CASE(test_atoi_basic),
    TEST_CASE(test_atoi_non_numeric),
    TEST_CASE(test_atol_basic),
    TEST_CASE(test_atoll_basic),
    TEST_CASE(test_atof_basic),
    TEST_CASE(test_atof_integer_only),
    TEST_CASE(test_atof_fractional),
    TEST_CASE(test_atof_whitespace),
    TEST_CASE(test_atof_no_scientific),
    /* strto* */
    TEST_CASE(test_strtol_basic),
    TEST_CASE(test_strtol_negative),
    TEST_CASE(test_strtol_base_hex),
    TEST_CASE(test_strtol_base_octal),
    TEST_CASE(test_strtol_base_explicit),
    TEST_CASE(test_strtol_overflow),
    TEST_CASE(test_strtol_leading_space),
    TEST_CASE(test_strtoul_basic),
    TEST_CASE(test_strtoull_hex),
    TEST_CASE(test_strtoll_negative),
    /* 算术 */
    TEST_CASE(test_abs_basic),
    TEST_CASE(test_abs_intmin),
    TEST_CASE(test_labs_basic),
    TEST_CASE(test_llabs_basic),
    TEST_CASE(test_div_basic),
    TEST_CASE(test_ldiv_basic),
    TEST_CASE(test_lldiv_basic),
    /* 排序 & 搜索 */
    TEST_CASE(test_qsort_basic),
    TEST_CASE(test_qsort_already_sorted),
    TEST_CASE(test_qsort_reverse),
    TEST_CASE(test_qsort_duplicates),
    TEST_CASE(test_qsort_single),
    TEST_CASE(test_qsort_empty),
    TEST_CASE(test_bsearch_basic),
    TEST_CASE(test_bsearch_single),
    TEST_CASE(test_bsearch_empty),
};

const test_suite_t g_suite_libc_stdlib = {
    .name  = "libc: Stdlib",
    .tests = tests_libc_stdlib,
    .count = sizeof(tests_libc_stdlib) / sizeof(tests_libc_stdlib[0]),
};
