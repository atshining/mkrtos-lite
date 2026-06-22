/**
 * @file test_libc_math.c
 * @brief libc 数学函数测试 (精选常用函数)
 *
 * 数学库约有 180 个函数 (移植自 musl)，本测试覆盖常用约 30 个函数。
 * 浮点比较使用近似相等 (fabs(actual - expected) < TOL)。
 *
 * 注意: ARM Cortex-M 平台双精度可能为软件模拟，
 * 精度容忍度需比 x86 平台放宽。
 */

#include "test_fw.h"
#include <math.h>
#include <float.h>

#define TOL_D  1e-12    /* double 精度容忍 */
#define TOL_F  1e-6     /* float 精度容忍 */
#define TOL_LOOSE 1e-4  /* 宽松容忍 (用于复合/近似计算) */

/* 判定两个 double 是否近似相等 */
static int d_eq(double a, double b, double tol)
{
    if (isinf(a) && isinf(b))
        return 1;
    if (isnan(a) || isnan(b))
        return 0;
    return fabs(a - b) < tol;
}

/* ================================================================
 * 三角函数
 * ================================================================ */

static int test_sin_basic(void)
{
    TEST_ASSERT(d_eq(sin(0.0), 0.0, TOL_D), "sin(0) = 0");
    TEST_ASSERT(d_eq(sin(M_PI / 2.0), 1.0, TOL_D), "sin(pi/2) = 1");
    TEST_ASSERT(d_eq(sin(M_PI), 0.0, TOL_LOOSE), "sin(pi) = 0");
    TEST_ASSERT(d_eq(sin(-M_PI / 2.0), -1.0, TOL_D), "sin(-pi/2) = -1");
    return 0;
}

static int test_cos_basic(void)
{
    TEST_ASSERT(d_eq(cos(0.0), 1.0, TOL_D), "cos(0) = 1");
    TEST_ASSERT(d_eq(cos(M_PI / 2.0), 0.0, TOL_LOOSE), "cos(pi/2) = 0");
    TEST_ASSERT(d_eq(cos(M_PI), -1.0, TOL_D), "cos(pi) = -1");
    return 0;
}

static int test_tan_basic(void)
{
    TEST_ASSERT(d_eq(tan(0.0), 0.0, TOL_D), "tan(0) = 0");
    TEST_ASSERT(d_eq(tan(M_PI / 4.0), 1.0, TOL_LOOSE), "tan(pi/4) = 1");
    return 0;
}

static int test_sin_cos_identity(void)
{
    /* sin²(x) + cos²(x) = 1 */
    double x;
    for (x = 0.0; x <= 2.0 * M_PI; x += 0.5)
    {
        double s = sin(x);
        double c = cos(x);
        TEST_ASSERT_FMT(d_eq(s * s + c * c, 1.0, TOL_LOOSE),
                        "sin^2+cos^2=1 at x=%.1f, got %.12f", x, s * s + c * c);
    }
    return 0;
}

static int test_asin_basic(void)
{
    TEST_ASSERT(d_eq(asin(0.0), 0.0, TOL_D), "asin(0) = 0");
    TEST_ASSERT(d_eq(asin(1.0), M_PI / 2.0, TOL_D), "asin(1) = pi/2");
    TEST_ASSERT(d_eq(asin(-1.0), -M_PI / 2.0, TOL_D), "asin(-1) = -pi/2");
    return 0;
}

static int test_acos_basic(void)
{
    TEST_ASSERT(d_eq(acos(1.0), 0.0, TOL_D), "acos(1) = 0");
    TEST_ASSERT(d_eq(acos(0.0), M_PI / 2.0, TOL_D), "acos(0) = pi/2");
    TEST_ASSERT(d_eq(acos(-1.0), M_PI, TOL_D), "acos(-1) = pi");
    return 0;
}

static int test_atan_basic(void)
{
    TEST_ASSERT(d_eq(atan(0.0), 0.0, TOL_D), "atan(0) = 0");
    TEST_ASSERT(d_eq(atan(1.0), M_PI / 4.0, TOL_D), "atan(1) = pi/4");
    return 0;
}

static int test_atan2_basic(void)
{
    TEST_ASSERT(d_eq(atan2(1.0, 0.0), M_PI / 2.0, TOL_D), "atan2(1,0) = pi/2");
    TEST_ASSERT(d_eq(atan2(0.0, 1.0), 0.0, TOL_D), "atan2(0,1) = 0");
    TEST_ASSERT(d_eq(atan2(-1.0, 0.0), -M_PI / 2.0, TOL_D), "atan2(-1,0) = -pi/2");
    return 0;
}

/* ================================================================
 * 指数与对数
 * ================================================================ */

static int test_exp_basic(void)
{
    TEST_ASSERT(d_eq(exp(0.0), 1.0, TOL_D), "exp(0) = 1");
    TEST_ASSERT(d_eq(exp(1.0), M_E, TOL_D), "exp(1) = e");
    return 0;
}

static int test_log_basic(void)
{
    TEST_ASSERT(d_eq(log(1.0), 0.0, TOL_D), "log(1) = 0");
    TEST_ASSERT(d_eq(log(M_E), 1.0, TOL_D), "log(e) = 1");
    return 0;
}

static int test_log10_basic(void)
{
    TEST_ASSERT(d_eq(log10(1.0), 0.0, TOL_D), "log10(1) = 0");
    TEST_ASSERT(d_eq(log10(10.0), 1.0, TOL_D), "log10(10) = 1");
    TEST_ASSERT(d_eq(log10(100.0), 2.0, TOL_D), "log10(100) = 2");
    return 0;
}

static int test_sqrt_basic(void)
{
    TEST_ASSERT(d_eq(sqrt(0.0), 0.0, TOL_D), "sqrt(0) = 0");
    TEST_ASSERT(d_eq(sqrt(1.0), 1.0, TOL_D), "sqrt(1) = 1");
    TEST_ASSERT(d_eq(sqrt(4.0), 2.0, TOL_D), "sqrt(4) = 2");
    TEST_ASSERT(d_eq(sqrt(2.0), M_SQRT2, TOL_D), "sqrt(2) = M_SQRT2");
    return 0;
}

static int test_pow_basic(void)
{
    TEST_ASSERT(d_eq(pow(2.0, 0.0), 1.0, TOL_D), "pow(2,0) = 1");
    TEST_ASSERT(d_eq(pow(2.0, 3.0), 8.0, TOL_D), "pow(2,3) = 8");
    TEST_ASSERT(d_eq(pow(2.0, -1.0), 0.5, TOL_D), "pow(2,-1) = 0.5");
    TEST_ASSERT(d_eq(pow(4.0, 0.5), 2.0, TOL_D), "pow(4,0.5) = 2 (sqrt)");
    TEST_ASSERT(d_eq(pow(0.0, 5.0), 0.0, TOL_D), "pow(0,5) = 0");
    return 0;
}

static int test_log_exp_inverse(void)
{
    /* log(exp(x)) = x */
    double x;
    for (x = 0.1; x <= 2.0; x += 0.3)
    {
        TEST_ASSERT_FMT(d_eq(log(exp(x)), x, TOL_LOOSE),
                        "log(exp(x))=x at x=%.2f", x);
    }
    return 0;
}

/* ================================================================
 * 双曲函数
 * ================================================================ */

static int test_sinh_basic(void)
{
    TEST_ASSERT(d_eq(sinh(0.0), 0.0, TOL_D), "sinh(0) = 0");
    return 0;
}

static int test_cosh_basic(void)
{
    TEST_ASSERT(d_eq(cosh(0.0), 1.0, TOL_D), "cosh(0) = 1");
    return 0;
}

static int test_tanh_basic(void)
{
    TEST_ASSERT(d_eq(tanh(0.0), 0.0, TOL_D), "tanh(0) = 0");
    return 0;
}

static int test_cosh_sinh_identity(void)
{
    /* cosh²(x) - sinh²(x) = 1 */
    double x;
    for (x = 0.0; x <= 1.0; x += 0.2)
    {
        double ch = cosh(x);
        double sh = sinh(x);
        TEST_ASSERT_FMT(d_eq(ch * ch - sh * sh, 1.0, TOL_LOOSE),
                        "cosh^2-sinh^2=1 at x=%.1f", x);
    }
    return 0;
}

/* ================================================================
 * 取整函数
 * ================================================================ */

static int test_ceil_basic(void)
{
    TEST_ASSERT_EQ((long)ceil(3.14), 4L, "ceil(3.14) = 4");
    TEST_ASSERT_EQ((long)ceil(-3.14), -3L, "ceil(-3.14) = -3");
    TEST_ASSERT_EQ((long)ceil(5.0), 5L, "ceil(5) = 5");
    TEST_ASSERT_EQ((long)ceil(0.0), 0L, "ceil(0) = 0");
    return 0;
}

static int test_floor_basic(void)
{
    TEST_ASSERT_EQ((long)floor(3.14), 3L, "floor(3.14) = 3");
    TEST_ASSERT_EQ((long)floor(-3.14), -4L, "floor(-3.14) = -4");
    TEST_ASSERT_EQ((long)floor(5.0), 5L, "floor(5) = 5");
    TEST_ASSERT_EQ((long)floor(0.0), 0L, "floor(0) = 0");
    return 0;
}

static int test_trunc_basic(void)
{
    TEST_ASSERT_EQ((long)trunc(3.14), 3L, "trunc(3.14) = 3");
    TEST_ASSERT_EQ((long)trunc(-3.14), -3L, "trunc(-3.14) = -3");
    TEST_ASSERT_EQ((long)trunc(0.0), 0L, "trunc(0) = 0");
    return 0;
}

static int test_round_basic(void)
{
    TEST_ASSERT_EQ((long)round(3.14), 3L, "round(3.14) = 3");
    TEST_ASSERT_EQ((long)round(3.6), 4L, "round(3.6) = 4");
    TEST_ASSERT_EQ((long)round(-3.14), -3L, "round(-3.14) = -3");
    TEST_ASSERT_EQ((long)round(-3.6), -4L, "round(-3.6) = -4");
    TEST_ASSERT_EQ((long)round(2.5), 3L, "round(2.5) = 3 (round half away)");
    return 0;
}

static int test_rint_basic(void)
{
    /* rint 舍入到最近整数，按当前舍入模式 */
    TEST_ASSERT(d_eq(rint(3.14), 3.0, TOL_D), "rint(3.14) = 3");
    TEST_ASSERT(d_eq(rint(-3.14), -3.0, TOL_D), "rint(-3.14) = -3");
    return 0;
}

/* ================================================================
 * 绝对值与符号
 * ================================================================ */

static int test_fabs_basic(void)
{
    TEST_ASSERT(d_eq(fabs(3.14), 3.14, TOL_D), "fabs(3.14) = 3.14");
    TEST_ASSERT(d_eq(fabs(-3.14), 3.14, TOL_D), "fabs(-3.14) = 3.14");
    TEST_ASSERT(d_eq(fabs(0.0), 0.0, TOL_D), "fabs(0) = 0");
    TEST_ASSERT(d_eq(fabs(-0.0), 0.0, TOL_D), "fabs(-0) = 0");
    return 0;
}

static int test_fmod_basic(void)
{
    TEST_ASSERT(d_eq(fmod(5.0, 2.0), 1.0, TOL_D), "fmod(5,2) = 1");
    TEST_ASSERT(d_eq(fmod(5.5, 2.0), 1.5, TOL_D), "fmod(5.5,2) = 1.5");
    TEST_ASSERT(d_eq(fmod(5.0, 5.0), 0.0, TOL_D), "fmod(5,5) = 0");
    return 0;
}

static int test_fmin_basic(void)
{
    TEST_ASSERT(d_eq(fmin(3.0, 5.0), 3.0, TOL_D), "fmin(3,5) = 3");
    TEST_ASSERT(d_eq(fmin(-1.0, -2.0), -2.0, TOL_D), "fmin(-1,-2) = -2");
    return 0;
}

static int test_fmax_basic(void)
{
    TEST_ASSERT(d_eq(fmax(3.0, 5.0), 5.0, TOL_D), "fmax(3,5) = 5");
    TEST_ASSERT(d_eq(fmax(-1.0, -2.0), -1.0, TOL_D), "fmax(-1,-2) = -1");
    return 0;
}

static int test_fdim_basic(void)
{
    /* fdim(x, y) = max(x - y, 0) */
    TEST_ASSERT(d_eq(fdim(5.0, 3.0), 2.0, TOL_D), "fdim(5,3) = 2");
    TEST_ASSERT(d_eq(fdim(3.0, 5.0), 0.0, TOL_D), "fdim(3,5) = 0");
    TEST_ASSERT(d_eq(fdim(3.0, 3.0), 0.0, TOL_D), "fdim(3,3) = 0");
    return 0;
}

static int test_copysign_basic(void)
{
    TEST_ASSERT(d_eq(copysign(1.0, -2.0), -1.0, TOL_D), "copysign(1,-2) = -1");
    TEST_ASSERT(d_eq(copysign(-3.0, 4.0), 3.0, TOL_D), "copysign(-3,4) = 3");
    return 0;
}

/* ================================================================
 * 特殊值测试
 * ================================================================ */

static int test_sqrt_negative(void)
{
    double r = sqrt(-1.0);
    TEST_ASSERT(isnan(r), "sqrt(-1) is NaN");
    return 0;
}

static int test_log_zero(void)
{
    double r = log(0.0);
    TEST_ASSERT(isinf(r) && r < 0, "log(0) = -inf");
    return 0;
}

static int test_exp_large(void)
{
    double r = exp(1000.0);
    TEST_ASSERT(isinf(r), "exp(1000) = inf");
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static const test_case_t tests_libc_math[] = {
    /* 三角 */
    TEST_CASE(test_sin_basic),
    TEST_CASE(test_cos_basic),
    TEST_CASE(test_tan_basic),
    TEST_CASE(test_sin_cos_identity),
    TEST_CASE(test_asin_basic),
    TEST_CASE(test_acos_basic),
    TEST_CASE(test_atan_basic),
    TEST_CASE(test_atan2_basic),
    /* 指数/对数 */
    TEST_CASE(test_exp_basic),
    TEST_CASE(test_log_basic),
    TEST_CASE(test_log10_basic),
    TEST_CASE(test_sqrt_basic),
    TEST_CASE(test_pow_basic),
    TEST_CASE(test_log_exp_inverse),
    /* 双曲 */
    TEST_CASE(test_sinh_basic),
    TEST_CASE(test_cosh_basic),
    TEST_CASE(test_tanh_basic),
    TEST_CASE(test_cosh_sinh_identity),
    /* 取整 */
    TEST_CASE(test_ceil_basic),
    TEST_CASE(test_floor_basic),
    TEST_CASE(test_trunc_basic),
    TEST_CASE(test_round_basic),
    TEST_CASE(test_rint_basic),
    /* 绝对值与符号 */
    TEST_CASE(test_fabs_basic),
    TEST_CASE(test_fmod_basic),
    TEST_CASE(test_fmin_basic),
    TEST_CASE(test_fmax_basic),
    TEST_CASE(test_fdim_basic),
    TEST_CASE(test_copysign_basic),
    /* 特殊值 */
    TEST_CASE(test_sqrt_negative),
    TEST_CASE(test_log_zero),
    TEST_CASE(test_exp_large),
};

const test_suite_t g_suite_libc_math = {
    .name  = "libc: Math",
    .tests = tests_libc_math,
    .count = sizeof(tests_libc_math) / sizeof(tests_libc_math[0]),
};
