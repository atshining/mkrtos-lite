/**
 * @file test_fw.h
 * @brief 用户态系统调用测试框架 (header-only)
 *
 * 提供断言宏、测试用例/套件结构、运行器函数。
 * 每个测试用例开头应调用 test_cleanup_fds() 清理 fd 3-15，
 * 防止 FD 泄漏影响后续测试。
 */

#pragma once

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <err.h>

/* ================================================================
 * FD 清理辅助
 * ================================================================ */

/**
 * @brief 关闭 fd 3 及以上，清理测试残留 (容错 EBADF)
 *
 * fd 0/1/2 是内核预打开的 stdin/stdout/stderr，不关闭。
 * 每个测试用例开头应调用此函数。
 * 使用足够大的上限 (128) 以适配不同的 CONFIG_VFS_FD_MAX 值。
 */
static inline void test_cleanup_fds(void)
{
    for (int i = 3; i < 128; i++)
    {
        close(i); /* 忽略返回值，fd 可能未打开 */
    }
}

/* ================================================================
 * 断言宏
 * ================================================================ */

/**
 * @brief 条件断言，失败打印消息并返回 -1
 */
#define TEST_ASSERT(cond, msg)                                              \
    do {                                                                    \
        if (!(cond)) {                                                      \
            printf("  [FAIL] %s (%s:%d)\n", msg, __FILE__, __LINE__);       \
            return -1;                                                      \
        }                                                                   \
    } while (0)

/**
 * @brief 带格式化消息的断言
 */
#define TEST_ASSERT_FMT(cond, fmt, ...)                                     \
    do {                                                                    \
        if (!(cond)) {                                                      \
            printf("  [FAIL] " fmt " (%s:%d)\n",                            \
                   ##__VA_ARGS__, __FILE__, __LINE__);                      \
            return -1;                                                      \
        }                                                                   \
    } while (0)

/**
 * @brief 期望 errno 为特定值
 *
 * 执行表达式 expr，检查 errno 是否等于 expected_err。
 * 适用于返回 -1 并设置 errno 的系统调用封装。
 */
#define TEST_ASSERT_ERRNO(expr, expected_err, msg)                          \
    do {                                                                    \
        errno = 0;                                                          \
        volatile long _r = (long)(expr);                                    \
        (void)_r;                                                           \
        if (errno != (expected_err)) {                                      \
            printf("  [FAIL] %s: expected errno=%d, got %d (%s:%d)\n",      \
                   msg, expected_err, errno, __FILE__, __LINE__);          \
            return -1;                                                      \
        }                                                                   \
    } while (0)

/**
 * @brief 检查返回值为非负 (成功)
 */
#define TEST_ASSERT_OK(expr, msg)                                           \
    do {                                                                    \
        long _ret = (long)(expr);                                           \
        if (_ret < 0) {                                                     \
            printf("  [FAIL] %s: returned %ld, errno=%d (%s:%d)\n",         \
                   msg, _ret, errno, __FILE__, __LINE__);                  \
            return -1;                                                      \
        }                                                                   \
    } while (0)

/**
 * @brief 检查返回值 == expected
 */
#define TEST_ASSERT_EQ(expr, expected, msg)                                 \
    do {                                                                    \
        long _ret = (long)(expr);                                           \
        long _exp = (long)(expected);                                       \
        if (_ret != _exp) {                                                 \
            printf("  [FAIL] %s: expected %ld, got %ld (%s:%d)\n",          \
                   msg, _exp, _ret, __FILE__, __LINE__);                   \
            return -1;                                                      \
        }                                                                   \
    } while (0)

/* ================================================================
 * 测试用例和套件结构
 * ================================================================ */

typedef struct test_case {
    const char *name;
    int (*func)(void);          /* 返回 0 表示通过，-1 表示失败 */
} test_case_t;

typedef struct test_suite {
    const char *name;
    const test_case_t *tests;
    int count;
} test_suite_t;

/**
 * @brief 测试统计结果
 */
typedef struct test_result {
    int passed;
    int failed;
    int suites;
} test_result_t;

#define TEST_CASE(fn) { #fn, fn }

/* ================================================================
 * 套件运行器 (在 main.c 中调用)
 * ================================================================ */

/**
 * @brief 运行一个测试套件中的所有用例
 *
 * @param suite  测试套件
 * @param total  累计统计 (可为 NULL，表示不需要累计)
 */
static inline void run_test_suite(const test_suite_t *suite, test_result_t *total)
{
    int passed = 0, failed = 0;

    printf("=== Suite: %s ===\n", suite->name);

    for (int i = 0; i < suite->count; i++)
    {
        const test_case_t *tc = &suite->tests[i];
        printf("  %-40s ... ", tc->name);
        if (tc->func() == 0)
        {
            printf("PASS\n");
            passed++;
        }
        else
        {
            /* 失败信息已在断言宏中打印 */
            failed++;
        }

        /* 让出 CPU 供 idle 线程回收僵尸，防止 kmem 耗尽 */
        usleep(20000);
    }

    printf("  Result: %d passed, %d failed, %d total\n\n",
           passed, failed, suite->count);

    if (total)
    {
        total->passed += passed;
        total->failed += failed;
        total->suites++;
    }
}
