/**
 * @file test_fpu.c
 * @brief FPU 上下文保存/恢复测试
 *
 * 验证内核的 SVC handler 和 PendSV 在 FPU 使能时正确保存/恢复
 * s0-s15 及 FPSCR 寄存器。仅在 MKRTOS_USE_FPU 定义时编译。
 *
 * 原理：
 *   - 内核永远不使用浮点计算，FPU 上下文仅对用户态线程有意义。
 *   - Cortex-M 硬件惰性压栈（lazy stacking）在异常入口时自动保存
 *     s0-s15 + FPSCR，异常返回时自动恢复。
 *   - syscall.S 在 SYS_CALL 路径中检测 EXC_RETURN bit4：
 *     * bit4=1 → 硬件已压栈 FPU 扩展帧 → 线程使用过 FPU
 *     * bit4=0 → 硬件未压栈 → 内核预留 0x48 字节空间
 *
 * 限制：
 *   - 仅测试 s0-s15（fpv4-sp-d16 架构仅 16 个单精度寄存器）
 *   - 依赖 GCC inline asm 和 VFP 指令
 *   - 需要 -mfloat-abi=softfp 或 hard 才能使用 FPU 指令
 */

#ifdef MKRTOS_USE_FPU

#include "test_fw.h"
#include <syscall.h>
#include <math.h>
#include <pthread.h>
#include <unistd.h>
#include <stdint.h>

/* ================================================================
 * 辅助宏
 * ================================================================ */

#define FPU_REG_COUNT 16
#define FPU_TOL 1e-6f

/* 多线程测试栈 */
#define FPU_THREAD_STACK 8192
static unsigned char g_fpu_stack_a[FPU_THREAD_STACK] __attribute__((aligned(8)));
static unsigned char g_fpu_stack_b[FPU_THREAD_STACK] __attribute__((aligned(8)));

/* ================================================================
 * 魔数表：16 个唯一浮点值，用于寄存器保存验证
 * ================================================================ */

static const float g_fpu_magic[FPU_REG_COUNT] = {
    1.1f, 2.2f, 3.3f, 4.4f, 5.5f, 6.6f, 7.7f, 8.8f,
    9.9f, 10.1f, 11.2f, 12.3f, 13.4f, 14.5f, 15.6f, 16.7f
};

/* ================================================================
 * 内联汇编辅助：加载/存储全部 16 个 FPU 寄存器
 *
 * 使用 vldr/vstr offset 寻址，不修改基址寄存器，
 * 避免复杂的内联汇编约束。clobber "memory" 阻止编译器
 * 在加载和存储之间插入额外浮点操作。
 * ================================================================ */

/**
 * @brief 将魔数表加载到 s0-s15
 */
static inline void fpu_load_all(const float *src)
{
    __asm__ __volatile__(
        "vldr s0,  [%0, #0]\n"
        "vldr s1,  [%0, #4]\n"
        "vldr s2,  [%0, #8]\n"
        "vldr s3,  [%0, #12]\n"
        "vldr s4,  [%0, #16]\n"
        "vldr s5,  [%0, #20]\n"
        "vldr s6,  [%0, #24]\n"
        "vldr s7,  [%0, #28]\n"
        "vldr s8,  [%0, #32]\n"
        "vldr s9,  [%0, #36]\n"
        "vldr s10, [%0, #40]\n"
        "vldr s11, [%0, #44]\n"
        "vldr s12, [%0, #48]\n"
        "vldr s13, [%0, #52]\n"
        "vldr s14, [%0, #56]\n"
        "vldr s15, [%0, #60]\n"
        :: "r"(src)
        : "memory"
    );
}

/**
 * @brief 将 s0-s15 存储到目标数组
 */
static inline void fpu_store_all(float *dst)
{
    __asm__ __volatile__(
        "vstr s0,  [%0, #0]\n"
        "vstr s1,  [%0, #4]\n"
        "vstr s2,  [%0, #8]\n"
        "vstr s3,  [%0, #12]\n"
        "vstr s4,  [%0, #16]\n"
        "vstr s5,  [%0, #20]\n"
        "vstr s6,  [%0, #24]\n"
        "vstr s7,  [%0, #28]\n"
        "vstr s8,  [%0, #32]\n"
        "vstr s9,  [%0, #36]\n"
        "vstr s10, [%0, #40]\n"
        "vstr s11, [%0, #44]\n"
        "vstr s12, [%0, #48]\n"
        "vstr s13, [%0, #52]\n"
        "vstr s14, [%0, #56]\n"
        "vstr s15, [%0, #60]\n"
        :: "r"(dst)
        : "memory"
    );
}

/**
 * @brief 验证全部 16 个浮点寄存器与魔数表一致
 */
static int fpu_verify_all(const float *after, const float *magic,
                          const char *tag)
{
    for (int i = 0; i < FPU_REG_COUNT; i++)
    {
        if (fabsf(after[i] - magic[i]) >= FPU_TOL)
        {
            printf("  [FAIL] %s: s%d corrupted, expected %.6f, got %.6f\n",
                   tag, i, (double)magic[i], (double)after[i]);
            return -1;
        }
    }
    return 0;
}

/* ================================================================
 * 测试 1: s0-s15 跨单次 syscall 保存
 * ================================================================ */

/**
 * @brief 验证 s0-s15 在单次 syscall 前后保持不变
 *
 * noinline + volatile 数组确保编译器不会在加载/存储之间
 * 插入额外浮点操作破坏测试值。
 */
__attribute__((noinline))
static int test_fpu_s0_s15_preserved(void)
{
    test_cleanup_fds();

    volatile float after[FPU_REG_COUNT];
    const float *magic = g_fpu_magic;

    /* 加载魔数值到 s0-s15 */
    fpu_load_all(magic);

    /* 调用无害 syscall: close(-1) 预期 EBADF，无副作用 */
    volatile long dummy = __syscall(SYS_close, -1, 0, 0);
    (void)dummy;

    /* 读回 s0-s15 */
    fpu_store_all((float *)after);

    return fpu_verify_all((const float *)after, magic, "s0-s15");
}

/* ================================================================
 * 测试 2: 多次 syscall 后寄存器保持
 * ================================================================ */

__attribute__((noinline))
static int test_fpu_multiple_syscalls(void)
{
    test_cleanup_fds();

    volatile float after[FPU_REG_COUNT];
    const float *magic = g_fpu_magic;

    fpu_load_all(magic);

    /* 连续调用 5 个不同 syscall */
    volatile long r1 = __syscall(SYS_close, -1,   0, 0);
    volatile long r2 = __syscall(SYS_write, -1,   0, 0);
    volatile long r3 = __syscall(SYS_read,  -1,   0, 0);
    volatile long r4 = __syscall(SYS_lseek, -1,   0, 0);
    volatile long r5 = __syscall(SYS_close, -100, 0, 0);
    (void)r1; (void)r2; (void)r3; (void)r4; (void)r5;

    fpu_store_all((float *)after);

    return fpu_verify_all((const float *)after, magic, "multi-syscall");
}

/* ================================================================
 * 测试 3: FPSCR 跨 syscall 保存
 * ================================================================ */

/**
 * @brief 验证 FPSCR（浮点状态控制寄存器）在 syscall 前后不变
 */
__attribute__((noinline))
static int test_fpu_fpscr_preserved(void)
{
    test_cleanup_fds();

    uint32_t fpscr_before, fpscr_after;

    __asm__ __volatile__("vmrs %0, fpscr" : "=r"(fpscr_before));

    volatile long dummy = __syscall(SYS_close, -1, 0, 0);
    (void)dummy;

    __asm__ __volatile__("vmrs %0, fpscr" : "=r"(fpscr_after));

    TEST_ASSERT_FMT(fpscr_before == fpscr_after,
                    "FPSCR corrupted: before=0x%lx, after=0x%lx",
                    (unsigned long)fpscr_before, (unsigned long)fpscr_after);

    return 0;
}

/* ================================================================
 * 测试 4: 浮点运算跨 syscall 正确性（矩阵乘法）
 * ================================================================ */

__attribute__((noinline))
static int test_fpu_compute_across_syscall(void)
{
    test_cleanup_fds();

    /*
     * 2x2 矩阵乘法，同时使用多个 FPU 寄存器：
     *   a = [1.5 2.5]   b = [5.0 6.0]   c = a × b
     *       [3.5 4.5]       [7.0 8.0]
     */
    float a[4] = { 1.5f, 2.5f, 3.5f, 4.5f };
    float b[4] = { 5.0f, 6.0f, 7.0f, 8.0f };
    float c[4];

    c[0] = a[0] * b[0] + a[1] * b[2]; /* 1.5*5 + 2.5*7 = 7.5+17.5 = 25 */
    c[1] = a[0] * b[1] + a[1] * b[3]; /* 1.5*6 + 2.5*8 = 9+20 = 29   */
    c[2] = a[2] * b[0] + a[3] * b[2]; /* 3.5*5 + 4.5*7 = 17.5+31.5=49*/
    c[3] = a[2] * b[1] + a[3] * b[3]; /* 3.5*6 + 4.5*8 = 21+36 = 57  */

    volatile long dummy = __syscall(SYS_close, -1, 0, 0);
    (void)dummy;

    TEST_ASSERT_FMT(fabsf(c[0] - 25.0f) < FPU_TOL,
                    "matmul c[0]: expected 25.0, got %.6f", (double)c[0]);
    TEST_ASSERT_FMT(fabsf(c[1] - 29.0f) < FPU_TOL,
                    "matmul c[1]: expected 29.0, got %.6f", (double)c[1]);
    TEST_ASSERT_FMT(fabsf(c[2] - 49.0f) < FPU_TOL,
                    "matmul c[2]: expected 49.0, got %.6f", (double)c[2]);
    TEST_ASSERT_FMT(fabsf(c[3] - 57.0f) < FPU_TOL,
                    "matmul c[3]: expected 57.0, got %.6f", (double)c[3]);

    return 0;
}

/* ================================================================
 * 测试 5: 三角函数跨 syscall 正确性
 * ================================================================ */

__attribute__((noinline))
static int test_fpu_trig_across_syscall(void)
{
    test_cleanup_fds();

    float x = 0.7853981633974483f; /* pi/4 */

    float s = sinf(x);
    float c = cosf(x);

    volatile long dummy = __syscall(SYS_close, -1, 0, 0);
    (void)dummy;

    /* sin(pi/4) = cos(pi/4) = sqrt(2)/2 ≈ 0.70710678 */
    float expected = 0.707107f;

    TEST_ASSERT_FMT(fabsf(s - expected) < 1e-4f,
                    "sin(pi/4): expected %.6f, got %.6f",
                    (double)expected, (double)s);
    TEST_ASSERT_FMT(fabsf(c - expected) < 1e-4f,
                    "cos(pi/4): expected %.6f, got %.6f",
                    (double)expected, (double)c);

    /* 恒等式: sin²(x) + cos²(x) = 1 */
    float identity = s * s + c * c;
    TEST_ASSERT_FMT(fabsf(identity - 1.0f) < 1e-4f,
                    "sin^2+cos^2: expected 1.0, got %.6f",
                    (double)identity);

    return 0;
}

/* ================================================================
 * 测试 6: 多线程 FPU 上下文隔离（最关键）
 *
 * 两个线程分别执行不同的浮点累加计算，验证 PendSV
 * 惰性压栈在多线程场景下正确隔离 FPU 上下文。
 *
 * 策略：
 *   阶段 1 — 串行：逐一线程独立运行，记录参考结果
 *   阶段 2 — 并发：两个线程同时运行，比较结果是否与参考值一致
 *   若 PendSV 未正确保存/恢复 FPU 寄存器，并发结果将显著偏离
 * ================================================================ */

struct fpu_thread_ctx {
    volatile float result;
    float start_val;
    float step;
    int iterations;
    int yield_interval;  /* 每 N 次迭代 yield */
};

static void *fpu_worker_sin_series(void *arg)
{
    struct fpu_thread_ctx *ctx = (struct fpu_thread_ctx *)arg;
    float x = ctx->start_val;
    float sum = 0.0f;

    for (int n = 0; n < ctx->iterations; n++)
    {
        x += ctx->step;
        sum += sinf(x);

        /* 主动让出 CPU 触发上下文切换 */
        if ((n % ctx->yield_interval) == 0)
            usleep(1000);
    }
    ctx->result = sum;
    return NULL;
}

static void *fpu_worker_cos_series(void *arg)
{
    struct fpu_thread_ctx *ctx = (struct fpu_thread_ctx *)arg;
    float x = ctx->start_val;
    float sum = 0.0f;

    for (int n = 0; n < ctx->iterations; n++)
    {
        x += ctx->step;
        sum += cosf(x);

        /* 与线程 A 不同的 yield 频率避免同步 */
        if ((n % ctx->yield_interval) == 0)
            usleep(1000);
    }
    ctx->result = sum;
    return NULL;
}

static int test_fpu_multithread_isolation(void)
{
    test_cleanup_fds();

    pthread_t ta, tb;
    struct fpu_thread_ctx ctx_a, ctx_b;
    float ref_a, ref_b;
    pthread_attr_t attr;

    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, FPU_THREAD_STACK);

#define FPU_ITERATIONS 500

    /* ================================================================
     * 阶段 1: 串行执行，获取参考值
     * ================================================================ */

    /* 线程 A 参考：累加 sin */
    ctx_a.start_val       = 0.0f;
    ctx_a.step            = 0.01f;
    ctx_a.iterations      = FPU_ITERATIONS;
    ctx_a.yield_interval  = 73;  /* 线程 A 专属 yield 间隔 */
    ctx_a.result          = 0.0f;

    pthread_attr_setstackaddr(&attr, g_fpu_stack_a);
    TEST_ASSERT_EQ(pthread_create(&ta, &attr, fpu_worker_sin_series, &ctx_a), 0,
                   "ref: pthread_create A");
    TEST_ASSERT_EQ(pthread_join(ta, NULL), 0, "ref: pthread_join A");
    ref_a = ctx_a.result;

    /* 让 idle 回收僵尸 */
    usleep(50000);

    /* 线程 B 参考：累加 cos（不同初始值） */
    ctx_b.start_val       = 0.3f;
    ctx_b.step            = 0.01f;
    ctx_b.iterations      = FPU_ITERATIONS;
    ctx_b.yield_interval  = 101;  /* 线程 B 专属 yield 间隔 */
    ctx_b.result          = 0.0f;

    pthread_attr_setstackaddr(&attr, g_fpu_stack_b);
    TEST_ASSERT_EQ(pthread_create(&tb, &attr, fpu_worker_cos_series, &ctx_b), 0,
                   "ref: pthread_create B");
    TEST_ASSERT_EQ(pthread_join(tb, NULL), 0, "ref: pthread_join B");
    ref_b = ctx_b.result;

    usleep(50000);

    /* 验证参考值有效（非零） */
    TEST_ASSERT_FMT(fabsf(ref_a) > 0.01f,
                    "ref A is non-trivial (got %.6f)", (double)ref_a);
    TEST_ASSERT_FMT(fabsf(ref_b) > 0.01f,
                    "ref B is non-trivial (got %.6f)", (double)ref_b);

    /* ================================================================
     * 阶段 2: 并发执行，比较结果
     * ================================================================ */

    ctx_a.result = 0.0f;
    ctx_b.result = 0.0f;

    /* 先创建 B，再创建 A，确保两者真正并发 */
    pthread_attr_setstackaddr(&attr, g_fpu_stack_b);
    TEST_ASSERT_EQ(pthread_create(&tb, &attr, fpu_worker_cos_series, &ctx_b), 0,
                   "concurrent: pthread_create B");
    pthread_attr_setstackaddr(&attr, g_fpu_stack_a);
    TEST_ASSERT_EQ(pthread_create(&ta, &attr, fpu_worker_sin_series, &ctx_a), 0,
                   "concurrent: pthread_create A");

    /* 等待两个线程完成 */
    TEST_ASSERT_EQ(pthread_join(ta, NULL), 0, "concurrent: pthread_join A");
    TEST_ASSERT_EQ(pthread_join(tb, NULL), 0, "concurrent: pthread_join B");

    /* 关键断言：并发结果与串行参考值一致 */
    TEST_ASSERT_FMT(fabsf(ctx_a.result - ref_a) < 0.01f,
                    "FPU isolation A: ref=%.6f, concurrent=%.6f (diff=%.6f)",
                    (double)ref_a, (double)ctx_a.result,
                    (double)fabsf(ctx_a.result - ref_a));
    TEST_ASSERT_FMT(fabsf(ctx_b.result - ref_b) < 0.01f,
                    "FPU isolation B: ref=%.6f, concurrent=%.6f (diff=%.6f)",
                    (double)ref_b, (double)ctx_b.result,
                    (double)fabsf(ctx_b.result - ref_b));

    usleep(50000);
    return 0;
}

/* ================================================================
 * 测试套件定义
 * ================================================================ */

static const test_case_t s_tests_fpu[] = {
    TEST_CASE(test_fpu_s0_s15_preserved),
    TEST_CASE(test_fpu_multiple_syscalls),
    TEST_CASE(test_fpu_fpscr_preserved),
    TEST_CASE(test_fpu_compute_across_syscall),
    TEST_CASE(test_fpu_trig_across_syscall),
    TEST_CASE(test_fpu_multithread_isolation),
};

const test_suite_t g_suite_fpu = {
    .name  = "FPU Context Preservation",
    .tests = s_tests_fpu,
    .count = sizeof(s_tests_fpu) / sizeof(s_tests_fpu[0]),
};

#endif /* MKRTOS_USE_FPU */
