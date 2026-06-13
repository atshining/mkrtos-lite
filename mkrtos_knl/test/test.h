/**
 * @file test.h
 * @author ATShining (1358745329@qq.com)
 * @brief 内核测试框架 - 极简单元测试
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

#include <types.h>
#include <printk.h>
#include <util.h>

/**
 * @brief 测试断言
 */
#define TEST_ASSERT(cond, msg)                                          \
    do                                                                  \
    {                                                                   \
        if (!(cond))                                                    \
        {                                                               \
            printkln("  [FAIL] %s (%s:%d)", msg, __FILE__, __LINE__);   \
            return -1;                                                  \
        }                                                               \
    } while (0)

/**
 * @brief 测试用例
 */
typedef struct test_case
{
    const char *name;       //!< 测试名称
    int (*func)(void);      //!< 测试函数，0表示通过
} test_case_t;

/**
 * @brief 测试套件
 */
typedef struct test_suite
{
    const char *name;       //!< 套件名称
    test_case_t *tests;     //!< 测试用例数组
    int count;              //!< 测试用例数量
} test_suite_t;

/**
 * @brief 运行所有测试套件
 */
void run_all_tests(void);
