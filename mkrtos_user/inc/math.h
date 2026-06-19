/**
 * @file math.h
 * @brief C 标准数学库 (C99/C11)
 *
 * 实现移植自 musl libc src/math/.
 * ARM 上 long double == double, 许多 float 函数有独立实现.
 */

#ifndef _MATH_H
#define _MATH_H

#ifdef __cplusplus
extern "C" {
#endif

#include <features.h>

/* ================================================================
 * 浮点类型别名
 * ================================================================ */
typedef float  float_t;
typedef double double_t;

/* ================================================================
 * 常量
 * ================================================================ */
#if defined(__GNUC__)
#define NAN       __builtin_nanf("")
#define INFINITY  __builtin_inff()
#else
#define NAN       (0.0f/0.0f)
#define INFINITY  1e5000f
#endif

#define HUGE_VALF  INFINITY
#define HUGE_VAL   ((double)INFINITY)
#define HUGE_VALL  ((long double)INFINITY)

#define MATH_ERRNO     1
#define MATH_ERREXCEPT 2
#define math_errhandling 2

#define FP_ILOGBNAN (-1 - 0x7fffffff)
#define FP_ILOGB0   FP_ILOGBNAN

#define FP_NAN       0
#define FP_INFINITE  1
#define FP_ZERO      2
#define FP_SUBNORMAL 3
#define FP_NORMAL    4

#define M_E         2.71828182845904523536
#define M_LOG2E     1.44269504088896340736
#define M_LOG10E    0.43429448190325182765
#define M_LN2       0.69314718055994530942
#define M_LN10      2.30258509299404568402
#define M_PI        3.14159265358979323846
#define M_PI_2      1.57079632679489661923
#define M_PI_4      0.78539816339744830962
#define M_1_PI      0.31830988618379067154
#define M_2_PI      0.63661977236758134308
#define M_2_SQRTPI  1.12837916709551257390
#define M_SQRT2     1.41421356237309504880
#define M_SQRT1_2   0.70710678118654752440

/* ================================================================
 * 浮点分类
 * ================================================================ */
int __fpclassify(double);
int __fpclassifyf(float);
int __fpclassifyl(long double);

static __inline unsigned __FLOAT_BITS(float __f)
{
    union { float __f; unsigned __i; } __u;
    __u.__f = __f;
    return __u.__i;
}

static __inline unsigned long long __DOUBLE_BITS(double __f)
{
    union { double __f; unsigned long long __i; } __u;
    __u.__f = __f;
    return __u.__i;
}

#define fpclassify(x) ( \
    sizeof(x) == sizeof(float) ? __fpclassifyf(x) : \
    sizeof(x) == sizeof(double) ? __fpclassify(x) : \
    __fpclassifyl(x))

#define isinf(x) ( \
    sizeof(x) == sizeof(float) ? (__FLOAT_BITS(x) & 0x7fffffff) == 0x7f800000 : \
    sizeof(x) == sizeof(double) ? (__DOUBLE_BITS(x) & -1ULL>>1) == 0x7ffULL<<52 : \
    __fpclassifyl(x) == FP_INFINITE)

#define isnan(x) ( \
    sizeof(x) == sizeof(float) ? (__FLOAT_BITS(x) & 0x7fffffff) > 0x7f800000 : \
    sizeof(x) == sizeof(double) ? (__DOUBLE_BITS(x) & -1ULL>>1) > 0x7ffULL<<52 : \
    __fpclassifyl(x) == FP_NAN)

#define isnormal(x) ( \
    sizeof(x) == sizeof(float) ? ((__FLOAT_BITS(x)+0x00800000) & 0x7fffffff) >= 0x01000000 : \
    sizeof(x) == sizeof(double) ? ((__DOUBLE_BITS(x)+(1ULL<<52)) & -1ULL>>1) >= 1ULL<<53 : \
    __fpclassifyl(x) == FP_NORMAL)

#define isfinite(x) ( \
    sizeof(x) == sizeof(float) ? (__FLOAT_BITS(x) & 0x7fffffff) < 0x7f800000 : \
    sizeof(x) == sizeof(double) ? (__DOUBLE_BITS(x) & -1ULL>>1) < 0x7ffULL<<52 : \
    __fpclassifyl(x) > FP_INFINITE)

int __signbit(double);
int __signbitf(float);

#define signbit(x) ( \
    sizeof(x) == sizeof(float) ? (int)(__FLOAT_BITS(x)>>31) : \
    sizeof(x) == sizeof(double) ? (int)(__DOUBLE_BITS(x)>>63) : \
    0)

/* ================================================================
 * 三角函数
 * ================================================================ */
double      acos(double);
float       acosf(float);
double      acosh(double);
float       acoshf(float);
double      asin(double);
float       asinf(float);
double      asinh(double);
float       asinhf(float);
double      atan(double);
float       atanf(float);
double      atan2(double, double);
float       atan2f(float, float);
double      atanh(double);
float       atanhf(float);
double      cos(double);
float       cosf(float);
double      cosh(double);
float       coshf(float);
double      sin(double);
float       sinf(float);
double      sinh(double);
float       sinhf(float);
double      tan(double);
float       tanf(float);
double      tanh(double);
float       tanhf(float);

/* ================================================================
 * 指数与对数
 * ================================================================ */
double      exp(double);
float       expf(float);
double      exp2(double);
float       exp2f(float);
double      exp10(double);
float       exp10f(float);
double      expm1(double);
float       expm1f(float);
double      log(double);
float       logf(float);
double      log2(double);
float       log2f(float);
double      log10(double);
float       log10f(float);
double      log1p(double);
float       log1pf(float);
double      frexp(double, int *);
float       frexpf(float, int *);
double      ldexp(double, int);
float       ldexpf(float, int);
double      modf(double, double *);
float       modff(float, float *);
double      scalbn(double, int);
float       scalbnf(float, int);
double      scalbln(double, long);
float       scalblnf(float, long);

/* ================================================================
 * 幂与根
 * ================================================================ */
double      pow(double, double);
float       powf(float, float);
double      sqrt(double);
float       sqrtf(float);
double      cbrt(double);
float       cbrtf(float);
double      hypot(double, double);
float       hypotf(float, float);

/* ================================================================
 * 取整
 * ================================================================ */
double      ceil(double);
float       ceilf(float);
double      floor(double);
float       floorf(float);
double      trunc(double);
float       truncf(float);
double      round(double);
float       roundf(float);
double      rint(double);
float       rintf(float);
long        lrint(double);
long        lrintf(float);
long long   llrint(double);
long long   llrintf(float);
long        lround(double);
long        lroundf(float);
long long   llround(double);
long long   llroundf(float);
double      nearbyint(double);
float       nearbyintf(float);

/* ================================================================
 * 绝对值与符号
 * ================================================================ */
double      fabs(double);
float       fabsf(float);
double      copysign(double, double);
float       copysignf(float, float);
double      fmax(double, double);
float       fmaxf(float, float);
double      fmin(double, double);
float       fminf(float, float);
double      fdim(double, double);
float       fdimf(float, float);

/* ================================================================
 * 余数与浮点操作
 * ================================================================ */
double      fmod(double, double);
float       fmodf(float, float);
double      remainder(double, double);
float       remainderf(float, float);
double      remquo(double, double, int *);
float       remquof(float, float, int *);
double      fma(double, double, double);
float       fmaf(float, float, float);
double      nextafter(double, double);
float       nextafterf(float, float);
double      nexttoward(double, long double);
float       nexttowardf(float, long double);

/* ================================================================
 * 特殊函数
 * ================================================================ */
double      erf(double);
float       erff(float);
double      erfc(double);
float       erfcf(float);
double      tgamma(double);
float       tgammaf(float);
double      lgamma(double);
float       lgammaf(float);

/* Bessel 函数 */
double      j0(double);
float       j0f(float);
double      j1(double);
float       j1f(float);
double      jn(int, double);
float       jnf(int, float);
double      y0(double);
float       y0f(float);
double      y1(double);
float       y1f(float);
double      yn(int, double);
float       ynf(int, float);

/* ================================================================
 * 其他
 * ================================================================ */
double      nan(const char *);
float       nanf(const char *);

int         ilogb(double);
int         ilogbf(float);
double      logb(double);
float       logbf(float);

#ifdef __cplusplus
}
#endif

#endif /* _MATH_H */
