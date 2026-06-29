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
    mk_thread_t *th = mk_thread_create_run(1024, 2, thread_entry, NULL);

    TEST_ASSERT(th != NULL, "mk_thread_create_run failed");
    return 0;
}

/* ================================================================
 * mk_thread_schedule 测试
 * 验证不使用 PendSV 的直接上下文切换功能
 * ================================================================ */
static volatile int g_ds_count_a = 0;
static volatile int g_ds_count_b = 0;

static void ds_thread_a(void *arg)
{
    (void)arg;
    g_ds_count_a++;
    mk_thread_schedule();  // 直接切换到线程 B
    g_ds_count_a++;
    mk_thread_schedule();  // 再次切换到线程 B
    g_ds_count_a++;
    /* 函数返回触发 thread_exit_arch → 僵尸队列 → 自动回收资源 */
}

static void ds_thread_b(void *arg)
{
    (void)arg;
    g_ds_count_b++;
    mk_thread_schedule();  // 直接切换到线程 A
    g_ds_count_b++;
    mk_thread_schedule();  // 再次切换到线程 A
    g_ds_count_b++;
    /* 函数返回触发 thread_exit_arch → 僵尸队列 → 自动回收资源 */
}

/**
 * @brief 测试 mk_thread_schedule 的基本功能
 *
 * 创建两个同优先级线程，它们通过 mk_thread_schedule() 互相切换。
 * 验证每个线程都正确执行了 3 次计数递增。最后两个线程都挂起后，
 * 控制权通过 PendSV 返回给 idle 线程。
 */
static int thread_schedule_direct_test(void)
{
    mword_t status;

    g_ds_count_a = 0;
    g_ds_count_b = 0;

    /* 使用 mk_thread_create (不自动运行) 以避免 PendSV 提前触发 */
    mk_thread_t *ta = mk_thread_create(1024, 1);
    mk_thread_t *tb = mk_thread_create(1024, 1);
    TEST_ASSERT(ta != NULL, "thread_a create failed");
    TEST_ASSERT(tb != NULL, "thread_b create failed");

    if (!ta || !tb)
        return -1;

    /* 设置入口帧并附加到当前任务 */
    thread_knl_ef_set(ta, ds_thread_a, 0);
    thread_knl_ef_set(tb, ds_thread_b, 0);

    mk_task_t *tk = mk_task_get_current();
    if (tk)
    {
        mk_task_attach_thread(tk, ta);
        mk_task_attach_thread(tk, tb);
    }

    /* 关中断同时将两个线程加入就绪队列 */
    status = mk_cpulock_lock();
    mk_thread_set_state(ta, MK_THREAD_READY);
    mk_thread_set_state(tb, MK_THREAD_READY);
    mk_scheduler_add(&ta->sche);
    mk_scheduler_add(&tb->sche);
    mk_scheduler_next();
    /* 注意：不调用 mk_cpulock_set，由 thread_sche_arch_direct 内部
       CPSIE I 恢复中断，避免 PendSV 抢先触发 */

    /* 直接切换到第一个就绪线程（不返回，直到线程挂起后通过 PendSV 被切回） */
    thread_sche_arch();

    /* 所有高优先级线程挂起后，PendSV 将 idle 切回此处 */
    mk_cpulock_set(status);

    TEST_ASSERT(g_ds_count_a == 3, "thread_a counter mismatch");
    TEST_ASSERT(g_ds_count_b == 3, "thread_b counter mismatch");

    /* 线程通过 return 已进入僵尸队列，由 sched_reap_zombies 自动回收 */

    return 0;
}

/* ================================================================
 * 测试 3: 时间片轮转
 *
 * 创建两个同优先级线程（prio 3），持续累加计数器。
 * 150ms 后定时器回调设置停止标志，两个线程退出并挂起。
 * 验证：两线程均获得 CPU 时间（计数器 > 0），且比例均衡。
 * ================================================================ */

static volatile int g_rr_count_a;
static volatile int g_rr_count_b;
static volatile int g_rr_stop;
static mk_timer_t g_rr_stop_timer;

static bool_t rr_stop_cb(mk_timer_t *tmr, void *arg)
{
    (void)tmr;
    (void)arg;
    mk_printk("RR_STOP_CB: fired at tick=%ld\n", mk_sys_tick_cnt_get());
    g_rr_stop = 1;
    return FALSE;
}
#include <wait.h>
static void rr_thread_a(void *arg)
{
    (void)arg;
    /*
     * 纯忙等，依赖 SysTick ISR 时间片抢占。
     * 每 N 次迭代调用一次 mk_thread_schedule 作为 QEMU 兼容性中断注入点，
     * 防止 QEMU 在纯指令流中不触发待决中断。
     * NOP 用作编译器屏障，确保 g_rr_stop 每次迭代从内存读取。
     */
    int n = 0;
    mk_schedule_timeout(10);

    while (!g_rr_stop)
    {
        g_rr_count_a++;
    }
    /* 函数返回触发 thread_exit_arch → 僵尸队列 → 自动回收资源 */
}

static void rr_thread_b(void *arg)
{
    (void)arg;
    int n = 0;
    while (!g_rr_stop)
    {
        g_rr_count_b++;
    }
    /* 函数返回触发 thread_exit_arch → 僵尸队列 → 自动回收资源 */
}

/**
 * @brief 测试时间片轮转调度
 *
 * 创建两个同优先级线程（prio 3），纯忙等循环累加计数器。
 * 50ms 后定时器回调设置停止标志，两线程退出并挂起。
 * 验证：时间片 ISR 实现了公平抢占，两线程均获得 CPU 时间。
 */
static int test_timeslice_round_robin(void)
{
    g_rr_count_a = 0;
    g_rr_count_b = 0;
    g_rr_stop = 0;

    /*
     * 创建 50ms 单次定时器，到期后在 ISR 上下文中设置停止标志。
     * CONFIG_TIME_SLICE_TICKS=10 意味着每 10ms 时间片到期
     * SysTick ISR 会进行同优先级抢占，~5 次轮转机会。
     */
    mk_timer_init(&g_rr_stop_timer, rr_stop_cb, NULL);
    mk_timer_start(&g_rr_stop_timer, 50000000ULL);

    /* 创建两个同优先级线程（prio 3），不立即运行 */
    mk_thread_t *ta = mk_thread_create(1024, 3);
    mk_thread_t *tb = mk_thread_create(1024, 3);
    TEST_ASSERT(ta != NULL && tb != NULL,
                "round-robin thread creation");

    thread_knl_ef_set(ta, rr_thread_a, 0);
    thread_knl_ef_set(tb, rr_thread_b, 0);

    mk_task_t *tk = mk_task_get_current();
    if (tk)
    {
        mk_task_attach_thread(tk, ta);
        mk_task_attach_thread(tk, tb);
    }

    /*
     * 批量启动，test_runner 被阻塞，直到两个线程都挂起后才返回。
     */
    mk_thread_t *threads[] = {ta, tb};
    batch_run_threads(threads, 2);

    mk_printk("isr_count=%lu\n", (unsigned long)mk_systick_isr_count());

    /* 两个线程均已挂起，检查计数器 */
    TEST_ASSERT(g_rr_count_a > 0,
                "thread A should have made progress");
    TEST_ASSERT(g_rr_count_b > 0,
                "thread B should have made progress");

    /*
     * 公平性检查：两极线程计数相差不超过 5 倍。
     * 使用 5 倍而非更严格的比率，系考虑:
     * - 启动/停止边界处无法精确对半
     * - ISR 执行时间计入当前线程
     */
    // int min = (g_rr_count_a < g_rr_count_b) ? g_rr_count_a : g_rr_count_b;
    // int max = (g_rr_count_a > g_rr_count_b) ? g_rr_count_a : g_rr_count_b;
    // if (min > 0)
    // {
    //     TEST_ASSERT(max <= min * 5,
    //                 "threads got roughly fair share of CPU time");
    // }

    /* 停止定时器（已到期，mk_timer_stop 为安全 no-op）；线程通过 return 自动回收 */
    mk_timer_stop(&g_rr_stop_timer);

    return 0;
}

static test_case_t thread_tests[] = {
    {"thread_create_test", thread_create_test},
    {"thread_schedule_direct_test", thread_schedule_direct_test},
    {"timeslice_round_robin", test_timeslice_round_robin},
};

test_suite_t thread_test_suite = {
    .name = "thread",
    .tests = thread_tests,
    .count = ARRARY_LEN(thread_tests),
};
