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
#include <thread.h>
#include <scheduler.h>
#include <cpulock.h>
#include <asm/thread_arch.h>

/**
 * @brief 测试断言
 */
#define TEST_ASSERT(cond, msg)                                          \
    do                                                                  \
    {                                                                   \
        if (!(cond))                                                    \
        {                                                               \
            mk_printkln("  [FAIL] %s (%s:%d)", msg, __FILE__, __LINE__);   \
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

/**
 * @brief 批量启动线程 — 将线程加入就绪队列并直接调度
 *
 * 用于需要多个线程同时运行的测试场景。
 * 在线程上下文中调用，会立即切换到最高优先级线程执行。
 */
static inline void batch_run_threads(mk_thread_t **threads, int count)
{
    mword_t status = mk_cpulock_lock();
    for (int i = 0; i < count; i++)
    {
        mk_thread_set_state(threads[i], MK_THREAD_READY);
        mk_scheduler_add(&threads[i]->sche);
    }
    mk_scheduler_next();
    thread_sche_arch();
    mk_cpulock_set(status);
}
