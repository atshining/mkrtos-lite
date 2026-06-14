#include <test.h>
#include <thread.h>
#include <task.h>
#include <cpulock.h>
#include <arch.h>

static void thread_entry(void *arg)
{
    (void)arg;
}
static int thread_create_test(void)
{
    thread_t *th = thread_create_run(1024, 2, thread_entry, NULL);

    TEST_ASSERT(th != NULL, "thread_create_run failed");
    return 0;
}

/* ================================================================
 * thread_schedule_direct 测试
 * 验证不使用 PendSV 的直接上下文切换功能
 * ================================================================ */
static volatile int g_ds_count_a = 0;
static volatile int g_ds_count_b = 0;

static void ds_thread_a(void *arg)
{
    (void)arg;
    g_ds_count_a++;
    thread_schedule_direct();  // 直接切换到线程 B
    g_ds_count_a++;
    thread_schedule_direct();  // 再次切换到线程 B
    g_ds_count_a++;
    thread_suspend();          // 完成，挂起自身
}

static void ds_thread_b(void *arg)
{
    (void)arg;
    g_ds_count_b++;
    thread_schedule_direct();  // 直接切换到线程 A
    g_ds_count_b++;
    thread_schedule_direct();  // 再次切换到线程 A
    g_ds_count_b++;
    thread_suspend();          // 完成，挂起自身
}

/**
 * @brief 测试 thread_schedule_direct 的基本功能
 *
 * 创建两个同优先级线程，它们通过 thread_schedule_direct() 互相切换。
 * 验证每个线程都正确执行了 3 次计数递增。最后两个线程都挂起后，
 * 控制权通过 PendSV 返回给 idle 线程。
 */
static int thread_schedule_direct_test(void)
{
    mword_t status;

    g_ds_count_a = 0;
    g_ds_count_b = 0;

    /* 使用 thread_create (不自动运行) 以避免 PendSV 提前触发 */
    thread_t *ta = thread_create(1024, 1);
    thread_t *tb = thread_create(1024, 1);
    TEST_ASSERT(ta != NULL, "thread_a create failed");
    TEST_ASSERT(tb != NULL, "thread_b create failed");

    if (!ta || !tb)
        return -1;

    /* 设置入口帧并附加到当前任务 */
    thread_knl_ef_set(ta, ds_thread_a, 0);
    thread_knl_ef_set(tb, ds_thread_b, 0);

    task_t *tk = task_get_current();
    if (tk)
    {
        task_attach_thread(tk, ta);
        task_attach_thread(tk, tb);
    }

    /* 关中断同时将两个线程加入就绪队列 */
    status = cpulock_lock();
    thread_set_state(ta, THREAD_READY);
    thread_set_state(tb, THREAD_READY);
    scheduler_add(&ta->sche);
    scheduler_add(&tb->sche);
    scheduler_next();
    /* 注意：不调用 cpulock_set，由 thread_sche_arch_direct 内部
       CPSIE I 恢复中断，避免 PendSV 抢先触发 */

    /* 直接切换到第一个就绪线程（不返回，直到线程挂起后通过 PendSV 被切回） */
    thread_sche_arch_direct();

    /* 所有高优先级线程挂起后，PendSV 将 idle 切回此处 */
    cpulock_set(status);

    TEST_ASSERT(g_ds_count_a == 3, "thread_a counter mismatch");
    TEST_ASSERT(g_ds_count_b == 3, "thread_b counter mismatch");

    return 0;
}

static test_case_t thread_tests[] = {
    {"thread_create_test", thread_create_test},
    // {"thread_schedule_direct_test", thread_schedule_direct_test},
};

test_suite_t thread_test_suite = {
    .name = "thread",
    .tests = thread_tests,
    .count = ARRARY_LEN(thread_tests),
};
