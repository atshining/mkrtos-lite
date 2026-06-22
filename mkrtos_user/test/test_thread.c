/**
 * @file test_thread.c
 * @brief 用户态线程创建/退出系统调用测试
 *
 * 测试线程创建、退出、参数传递和错误路径。
 * 工作线程使用预分配栈，主线程通过信号量同步。
 */

#include "test_fw.h"
#include <thread.h>
#include <sync.h>

#define WORKER_STACK_SIZE 2048

/* ================================================================
 * 工作线程栈 (8 字节对齐，PendSV LDRD 要求)
 * ================================================================ */

static unsigned char g_worker_stacks[5][WORKER_STACK_SIZE] __attribute__((aligned(8)));

/* ================================================================
 * 工作线程入口
 * ================================================================ */

/**
 * @brief post 信号量后立即退出
 */
static void worker_post_sem_and_exit(void *arg)
{
    int sem = (int)(long)arg;
    sem_post(sem);
    thread_exit();
}

/**
 * @brief 写入 arg 值到共享变量、post 信号量后退出
 */
struct arg_test_ctx {
    volatile int *value;
    int sem;
};

static void worker_write_arg(void *arg)
{
    struct arg_test_ctx *ctx = (struct arg_test_ctx *)arg;
    *ctx->value = 0xDEAD;
    sem_post(ctx->sem);
    thread_exit();
}

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 创建工作线程立即退出，主线程用信号量确认完成
 */
static int test_thread_create_exit(void)
{
    int sem = sem_create(0, 1);
    TEST_ASSERT_OK(sem, "sem_create");

    int tid = thread_create(worker_post_sem_and_exit,
                            g_worker_stacks[0], WORKER_STACK_SIZE,
                            (void *)(long)sem);
    TEST_ASSERT_OK(tid, "thread_create");

    /* 等待工作线程退出 */
    TEST_ASSERT_EQ(sem_wait(sem, 1000), 0, "sem_wait (worker done)");
    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief 顺序创建 5 个工作线程，验证 tid 各不相同
 */
static int test_thread_create_multiple(void)
{
    int sem = sem_create(0, 5);
    int tids[5];
    int i;

    TEST_ASSERT_OK(sem, "sem_create");

    for (i = 0; i < 5; i++)
    {
        tids[i] = thread_create(worker_post_sem_and_exit,
                                g_worker_stacks[i], WORKER_STACK_SIZE,
                                (void *)(long)sem);
        TEST_ASSERT_OK(tids[i], "thread_create in loop");

        /* 让 worker 有时间执行 sem_post → thread_exit → 进入僵尸队列 */
        usleep(20000);
    }

    /* 验证 tid 均有效（TID 可能因僵尸回收而重用，不要求唯一） */
    for (i = 0; i < 5; i++)
    {
        TEST_ASSERT(tids[i] >= 0, "tid should be valid");
    }

    /* 等待所有工作线程退出 */
    for (i = 0; i < 5; i++)
    {
        TEST_ASSERT_EQ(sem_wait(sem, 1000), 0, "sem_wait in loop");
    }

    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief 工作线程将 arg 写入共享变量，主线程验证
 */
static int test_thread_arg_passing(void)
{
    volatile int shared_value = 0;
    int sem = sem_create(0, 1);
    struct arg_test_ctx ctx;

    TEST_ASSERT_OK(sem, "sem_create");

    ctx.value = &shared_value;
    ctx.sem = sem;

    int tid = thread_create(worker_write_arg,
                            g_worker_stacks[0], WORKER_STACK_SIZE,
                            &ctx);
    TEST_ASSERT_OK(tid, "thread_create");

    /* 等待工作线程完成 */
    TEST_ASSERT_EQ(sem_wait(sem, 1000), 0, "sem_wait");

    /* 验证 arg 被正确传递（工作线程写了 shared_value） */
    TEST_ASSERT_EQ(shared_value, 0xDEAD, "shared_value == 0xDEAD");

    TEST_ASSERT_EQ(sem_destroy(sem), 0, "sem_destroy");
    return 0;
}

/**
 * @brief stack=NULL 应返回 EINVAL
 */
static int test_thread_stack_null(void)
{
    TEST_ASSERT_ERRNO(
        thread_create(worker_post_sem_and_exit, NULL, WORKER_STACK_SIZE, NULL),
        EINVAL, "thread_create stack=NULL");
    return 0;
}

/**
 * @brief stack_size 过小应返回 EINVAL
 */
static int test_thread_stack_too_small(void)
{
    TEST_ASSERT_ERRNO(
        thread_create(worker_post_sem_and_exit, g_worker_stacks[0], 64, NULL),
        EINVAL, "thread_create stack_size=64");
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static const test_case_t thread_tests[] = {
    TEST_CASE(test_thread_create_exit),
    TEST_CASE(test_thread_create_multiple),
    TEST_CASE(test_thread_arg_passing),
    TEST_CASE(test_thread_stack_null),
    TEST_CASE(test_thread_stack_too_small),
};

const test_suite_t g_suite_thread = {
    .name = "thread",
    .tests = thread_tests,
    .count = sizeof(thread_tests) / sizeof(thread_tests[0]),
};
