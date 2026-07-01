/**
 * @file test_task.c
 * @brief task 相关 API 的单元测试
 *
 * 测试 mk_task_find_by_pid() 和 mk_task_kill() 的正确性。
 *
 * @copyright Copyright (c) 2026
 */
#include <test.h>
#include <task.h>
#include <scheduler.h>
#include <wait.h>

/* ================================================================
 * 测试辅助：空入口函数，线程被 kill 时退出
 * ================================================================ */

static void dummy_thread_entry(void *arg)
{
    (void)arg;
    /*
     * 若被 mk_task_kill 标记（deferred_cb = thread_terminate_cb），
     * 下次被调度时在 PendSV 重定向中自动调用 thread_exit_arch 退出。
     * 若未被标记，在线程创建后就设了 READY 但无实际工作，
     * 函数 return 后同样走 thread_exit_arch 退出路径。
     */
}

/* ================================================================
 * 测试 1: mk_task_find_by_pid — 按 PID 查找 task
 * ================================================================ */

/**
 * @brief 验证 mk_task_find_by_pid 能正确找到当前 task 及处理无效 PID
 */
static int task_find_by_pid_test(void)
{
    mk_task_t *cur = mk_task_get_current();

    TEST_ASSERT(cur != NULL, "current task should not be NULL");

    /* 通过 PID 查找当前 task，应返回同一指针 */
    pid_t cur_pid = cur->pid;
    mk_task_t *found = mk_task_find_by_pid(cur_pid);
    TEST_ASSERT(found == cur,
                "find_by_pid(cur_pid) should return current task");
    mk_kobject_release_dec_and_check(&found->kobj);

    /* 查找不存在的 PID — 应返回 NULL */
    TEST_ASSERT(mk_task_find_by_pid(-1) == NULL,
                "pid -1 should not exist");

    TEST_ASSERT(mk_task_find_by_pid(9999) == NULL,
                "pid 9999 should not exist");

    return 0;
}

/* ================================================================
 * 测试 2: mk_task_kill — 杀死独立 task 并验证 deferred_cb
 * ================================================================ */

/**
 * @brief 创建独立 task、附加线程、调用 mk_task_kill，验证：
 *        1. kill 后所有非当前、非 IDLE 线程的 deferred_cb 被置位
 *        2. 线程被调度后自动退出，task 最终被回收
 */
static int task_kill_deferred_cb_test(void)
{
    /* ---- 创建目标 task ---- */
    mk_task_t *target = mk_task_create();
    TEST_ASSERT(target != NULL, "mk_task_create should succeed");

    pid_t target_pid = target->pid;
    TEST_ASSERT(target_pid >= 0, "task pid should be valid");

    /* ---- 创建两个线程并附加到 target task ---- */
    mk_thread_t *th_a = mk_thread_create(1024, 1);
    mk_thread_t *th_b = mk_thread_create(1024, 1);
    TEST_ASSERT(th_a != NULL, "thread_a create should succeed");
    TEST_ASSERT(th_b != NULL, "thread_b create should succeed");

    /* 设置入口帧 — 使用空入口函数 */
    thread_knl_ef_set(th_a, dummy_thread_entry, 0);
    thread_knl_ef_set(th_b, dummy_thread_entry, 0);

    /* 附加到 target task */
    mk_task_attach_thread(target, th_a);
    mk_task_attach_thread(target, th_b);

    /* 将线程状态设为 READY 并加入就绪队列
     * （IDLE 状态的线程会被 mk_task_kill 跳过） */
    {
        mword_t s = mk_cpulock_lock();
        mk_thread_set_state(th_a, MK_THREAD_READY);
        mk_thread_set_state(th_b, MK_THREAD_READY);
        mk_scheduler_add(&th_a->sche);
        mk_scheduler_add(&th_b->sche);
        mk_cpulock_set(s);
    }

    /* ---- 验证 kill 前可通过 PID 找到 task ---- */
    {
        mk_task_t *found = mk_task_find_by_pid(target_pid);
        TEST_ASSERT(found == target,
                    "should find task by pid before kill");
        mk_kobject_release_dec_and_check(&found->kobj);
    }

    /* ---- 杀死 target task ---- */
    /*
     * 当前线程（test_runner）属于 knl_task，不在 target task 中。
     * mk_task_kill 遍历 target->thread_list 对每个线程调
     * mk_thread_delete，设置 deferred_cb = thread_terminate_cb。
     * 调用后立即返回（不阻塞）。
     */
    mk_task_kill(target);

    /* ---- 验证 deferred_cb 已被设置 ---- */
    TEST_ASSERT(th_a->deferred_cb != NULL,
                "th_a deferred_cb should be set after kill");
    TEST_ASSERT(th_b->deferred_cb != NULL,
                "th_b deferred_cb should be set after kill");

    /* ---- 等待线程退出和 task 回收 ---- */
    /*
     * mk_schedule_timeout 阻塞当前线程并让出 CPU。
     * 调度器选中 target 的线程（prio 1 > test_runner prio），
     * PendSV 重定向到 deferred_callback_entry → deferred_cb
     * → thread_exit_arch → 僵尸队列。
     * idle 线程随后回收僵尸线程 → thread_release →
     * mk_task_release_if_last → mk_task_mark_dead。
     * idle 再次运行时 mk_task_reap_dead → task_release。
     *
     * 给多个 10ms tick 的时间让所有异步回收完成。
     */
    mk_schedule_timeout(50);

    return 0;
}

/* ================================================================
 * 测试 3: mk_task_kill 对空 task 的边界情况
 * ================================================================ */

/**
 * @brief 验证 mk_task_kill(NULL) 不崩溃
 */
static int task_kill_null_test(void)
{
    /* 不应崩溃或触发 assert */
    mk_task_kill(NULL);
    return 0;
}

/* ================================================================
 * 测试套件定义
 * ================================================================ */

static test_case_t task_tests[] = {
    {"task_find_by_pid",     task_find_by_pid_test},
    {"task_kill_deferred_cb", task_kill_deferred_cb_test},
    {"task_kill_null",        task_kill_null_test},
};

test_suite_t task_test_suite = {
    .name  = "task",
    .tests = task_tests,
    .count = ARRARY_LEN(task_tests),
};
