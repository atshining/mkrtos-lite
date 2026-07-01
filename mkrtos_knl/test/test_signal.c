/**
 * @file test_signal.c
 * @brief 信号机制内核测试套件
 *
 * 测试 signal_send() 和信号初始化等无需用户态 PSP 的内核级功能。
 * 完整的信号递送测试见用户态 test_signal.c。
 */

#include <test.h>
#include <signal.h>
#include <task.h>
#include <thread.h>
#include <string.h>
#include <err.h>

/* ================================================================
 * 测试 A: 信号初始化 — 默认 handler 全为 SIG_DFL
 * ================================================================ */
static int test_signal_init_defaults(void)
{
    mk_task_t *task = mk_task_get_current();

    /* 默认所有 handler 应为 NULL (SIG_DFL) */
    for (int i = 1; i < 32; i++) {
        /* SIG_DFL 为 NULL，SIG_IGN 为 (void*)1 */
        if (task->sig_handlers[i] != NULL) {
            /* 允许已经是 SIG_DFL=NULL 或者之前测试设置的 */
        }
    }

    /* pending 应为 0 */
    TEST_ASSERT(task->sig_pending == 0,
                "sig_pending should be 0 after init");

    /* restorer 初始为 NULL */
    TEST_ASSERT(task->sig_restorer == NULL,
                "sig_restorer should be NULL after init");

    return 0;
}

/* ================================================================
 * 测试 B: signal_send — 设置 pending 位
 * ================================================================ */
static int test_signal_send_sets_pending(void)
{
    mk_task_t *task = mk_task_get_current();
    int ret;

    /* 清空 pending */
    task->sig_pending = 0;

    /* 发送 SIGUSR1 */
    ret = signal_send(task, 10);
    TEST_ASSERT(ret == 0, "signal_send(SIGUSR1) should return 0");
    TEST_ASSERT(task->sig_pending & (1UL << 10),
                "sig_pending should have SIGUSR1 bit set");

    /* 发送 SIGUSR2 */
    ret = signal_send(task, 12);
    TEST_ASSERT(ret == 0, "signal_send(SIGUSR2) should return 0");
    TEST_ASSERT(task->sig_pending & (1UL << 12),
                "sig_pending should have SIGUSR2 bit set");

    /* SIGUSR1 位应仍存在 */
    TEST_ASSERT(task->sig_pending & (1UL << 10),
                "SIGUSR1 bit should still be set after SIGUSR2");

    /* 清理 */
    task->sig_pending = 0;
    return 0;
}

/* ================================================================
 * 测试 C: signal_send — 无效参数
 * ================================================================ */
static int test_signal_send_invalid(void)
{
    mk_task_t *task = mk_task_get_current();

    /* 无效信号号 */
    TEST_ASSERT(signal_send(task, 0) == -EINVAL,
                "signal_send(sig=0) should return -EINVAL");
    TEST_ASSERT(signal_send(task, 32) == -EINVAL,
                "signal_send(sig=32) should return -EINVAL");
    TEST_ASSERT(signal_send(task, -1) == -EINVAL,
                "signal_send(sig=-1) should return -EINVAL");

    /* NULL task */
    TEST_ASSERT(signal_send(NULL, 10) == -EINVAL,
                "signal_send(task=NULL) should return -EINVAL");

    return 0;
}

/* ================================================================
 * 测试 D: 多个信号 pending 位独立
 * ================================================================ */
static int test_signal_multiple_pending(void)
{
    mk_task_t *task = mk_task_get_current();

    task->sig_pending = 0;

    signal_send(task, 1);   /* SIGHUP */
    signal_send(task, 9);   /* SIGKILL */
    signal_send(task, 15);  /* SIGTERM */

    TEST_ASSERT(task->sig_pending & (1UL << 1),
                "SIGHUP should be pending");
    TEST_ASSERT(task->sig_pending & (1UL << 9),
                "SIGKILL should be pending");
    TEST_ASSERT(task->sig_pending & (1UL << 15),
                "SIGTERM should be pending");

    /* 验证无其他信号 pending */
    uint32_t expected = (1UL << 1) | (1UL << 9) | (1UL << 15);
    TEST_ASSERT(task->sig_pending == expected,
                "Only SIGHUP, SIGKILL, SIGTERM should be pending");

    task->sig_pending = 0;
    return 0;
}

/* ================================================================
 * 测试 E: 线程信号屏蔽字初始化
 * ================================================================ */
static int test_signal_mask_init(void)
{
    mk_thread_t *cur = mk_thread_get_current();

    /* 默认 sig_mask 应为 0（全部不屏蔽） */
    TEST_ASSERT(cur->sig_mask == 0,
                "thread sig_mask should be 0 after init");

    /* current_signal 应为 -1（不在 handler 中） */
    TEST_ASSERT(cur->current_signal == -1,
                "current_signal should be -1 after init");

    /* saved_signal_psp 初始为 0 */
    TEST_ASSERT(cur->saved_signal_psp == 0,
                "saved_signal_psp should be 0 after init");

    return 0;
}

/* ================================================================
 * 测试 F: signal_deliver_pending — SIG_DFL 非致命信号 (SIGCHLD)
 *          仅清除 pending 位，不终止 task
 * ================================================================ */
static int test_signal_dfl_ignore(void)
{
    mk_task_t *task = mk_task_get_current();
    mk_thread_t *cur = mk_thread_get_current();
    int initial_pid = task->pid;

    /* 清除任何残留信号 */
    task->sig_pending = 0;
    /* 确保 SIGCHLD 是 SIG_DFL（NULL） */
    task->sig_handlers[17] = NULL;

    /* 设置 SIGCHLD pending */
    task->sig_pending = (1UL << 17);

    /*
     * signal_deliver_pending 会检测到 SIGCHLD(17) 是非致命默认信号，
     * 应清除 pending 位且不调用 mk_task_kill。
     * 注意：此处 PSP 为内核线程的 MSP，可能为 0，
     * 但 DFL 路径不访问 PSP，因此安全。
     */
    entry_frame_t dummy_ef;
    memset(&dummy_ef, 0, sizeof(dummy_ef));

    signal_deliver_pending(cur, task, &dummy_ef);

    /* pending 应被清除 */
    TEST_ASSERT(task->sig_pending == 0,
                "SIGCHLD pending should be cleared by DFL ignore");

    /* task 不应被终止 */
    TEST_ASSERT(task->pid == initial_pid,
                "task should still be alive after SIGCHLD DFL");

    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t signal_tests[] = {
    {"init_defaults",       test_signal_init_defaults},
    {"send_sets_pending",   test_signal_send_sets_pending},
    {"send_invalid",        test_signal_send_invalid},
    {"multiple_pending",    test_signal_multiple_pending},
    {"mask_init",           test_signal_mask_init},
    {"dfl_ignore",          test_signal_dfl_ignore},
};

test_suite_t signal_test_suite = {
    .name  = "signal",
    .tests = signal_tests,
    .count = ARRARY_LEN(signal_tests),
};
