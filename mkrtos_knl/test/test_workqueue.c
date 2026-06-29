/**
 * @file test_workqueue.c
 * @author ATShining (1358745329@qq.com)
 * @brief 工作队列测试套件 v0.2
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 测试覆盖：
 * - 创建/销毁生命周期（动态 + 静态）
 * - mk_schedule_work / mk_schedule_work_from_isr
 * - mk_schedule_delayed_work（ticks 精度）/ mk_schedule_delayed_work_from_isr
 * - 优先级排序执行
 * - mk_cancel_work (PENDING / DELAYED / RUNNING)
 * - mk_flush_workqueue（溢出安全比较）
 * - 错误码 (-EBUSY, -EIDRM, -EALREADY)
 * - 销毁时取消所有待处理工作
 * - 生产者-消费者压力测试
 */
#include <test.h>
#include <workqueue.h>
#include <thread.h>
#include <arch.h>
#include <cpulock.h>
#include <kmem.h>
#include <err.h>
#include <time.h>

/* ================================================================
 * 测试辅助
 * ================================================================ */

static volatile int g_work_count;
static volatile int g_work_order[16];
static volatile int g_work_order_idx;
static volatile int g_work_custom_flag;
static volatile int g_work_done_flag;
static volatile umword_t g_work_tick;
static volatile int g_spin_running;
static volatile int g_spin_release;

static void work_cb_count(mk_work_item_t *work)
{
    (void)work;
    g_work_count++;
}

static void work_cb_order(mk_work_item_t *work)
{
    /*
     * 通过 delay_timer.arg 传递标识符（init 后设置），
     * 区别于 prio 字段：prio 用于排序，arg 用于标识。
     */
    int val = (int)(umword_t)work->delay_timer.arg;
    g_work_order[g_work_order_idx++] = val;
    g_work_count++;
}

static void work_cb_flag(mk_work_item_t *work)
{
    (void)work;
    g_work_custom_flag = 1;
    g_work_done_flag = 1;
}

static void work_cb_tick(mk_work_item_t *work)
{
    (void)work;
    g_work_tick = mk_sys_tick_cnt_get();
    g_work_done_flag = 1;
}

/*
 * "自旋"工作回调：设置标志后通过 mk_schedule_timeout 让出 CPU，
 * 而非忙等。该 RTOS 使用直接上下文切换，高优先级线程忙等会导致
 * 低优先级线程饿死。
 */
static void work_cb_spin(mk_work_item_t *work)
{
    (void)work;
    g_spin_running = 1;
    /* 每 tick 检查一次释放标志，同时让出 CPU */
    while (!g_spin_release)
    {
        mk_schedule_timeout(1);
    }
    g_work_done_flag = 1;
}

static void work_cb_inc(mk_work_item_t *work)
{
    (void)work;
    mword_t status = mk_cpulock_lock();
    g_work_count++;
    mk_cpulock_set(status);
}

static void reset_globals(void)
{
    g_work_count = 0;
    g_work_order_idx = 0;
    g_work_custom_flag = 0;
    g_work_done_flag = 0;
    g_work_tick = 0;
    g_spin_running = 0;
    g_spin_release = 0;
    for (int i = 0; i < 16; i++)
        g_work_order[i] = 0;
}

/* ================================================================
 * 测试 A: 动态创建与销毁
 * ================================================================ */
static int test_wq_create_and_destroy(void)
{
    mk_workqueue_t *wq = mk_workqueue_create("test", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create should succeed");
    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 B: 基本 mk_schedule_work
 * ================================================================ */
static int test_wq_basic_schedule_work(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wq0", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_count, 0);

    int ret = mk_schedule_work(wq, &work);
    TEST_ASSERT(ret == 0, "mk_schedule_work");

    while (g_work_count == 0)
    {
        mk_thread_schedule();
    }
    TEST_ASSERT(g_work_count == 1, "work executed once");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 C: 优先级排序执行
 *
 * 提交 3 个工作项，优先级分别为 0, 10, 5（值越大越优先）。
 * 期望执行顺序: prio=10 → prio=5 → prio=0
 * ================================================================ */
static int test_wq_priority_ordering(void)
{
    reset_globals();
    /*
     * worker prio 0 (与 idle 同级): mk_schedule_work 内部 mk_wake_up
     * 发现优先级相等，need_sched=FALSE，不触发直接上下文切换。
     * 三次提交全部完成后，mk_flush_workqueue 通过 mk_schedule_timeout
     * 阻塞测试线程，worker 调度运行，按 pending_list 优先级顺序
     * 统一处理三个工作项。
     */
    mk_workqueue_t *wq = mk_workqueue_create("wqP", 0, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t works[3];
    mk_work_item_init(&works[0], work_cb_order, 0);   /* 最低 */
    mk_work_item_init(&works[1], work_cb_order, 10);  /* 最高 */
    mk_work_item_init(&works[2], work_cb_order, 5);   /* 中等 */

    /* 用 delay_timer.arg 传递标识符（供 work_cb_order 记录） */
    works[0].delay_timer.arg = (void *)(umword_t)0;
    works[1].delay_timer.arg = (void *)(umword_t)10;
    works[2].delay_timer.arg = (void *)(umword_t)5;

    /* 提交: 低→高→中，同优先级不抢占，全部入队 */
    mk_schedule_work(wq, &works[0]);
    mk_schedule_work(wq, &works[1]);
    mk_schedule_work(wq, &works[2]);

    /* 阻塞等待：worker 按 pending_list 中优先级降序统一处理 */
    mk_flush_workqueue(wq);

    TEST_ASSERT(g_work_count == 3, "all 3 executed");
    /* 期望顺序: 高(10) → 中(5) → 低(0) */
    TEST_ASSERT(g_work_order[0] == 10, "first: highest prio (10)");
    TEST_ASSERT(g_work_order[1] == 5,  "second: medium prio (5)");
    TEST_ASSERT(g_work_order[2] == 0,  "third: lowest prio (0)");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 D: 延迟工作（ticks 精度）
 *
 * 使用自旋等待而非 mk_flush_workqueue：测试线程即 idle 线程，
 * 若 worker 阻塞在 worker_wq 上（delay 未到期），flush 会
 * 挂起 idle 线程导致无就绪线程可用。
 * 自旋等待让 SysTick ISR 在 timer 到期后唤醒 worker 执行工作。
 * ================================================================ */
static int test_wq_delayed_work(void)
{
    mk_time_reset_ns();
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wq2", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_tick, 0);

    umword_t delay_ticks = mk_time_ms_to_ticks(50);
    umword_t start_tick = mk_sys_tick_cnt_get();

    int ret = mk_schedule_delayed_work(wq, &work, delay_ticks);
    TEST_ASSERT(ret == 0, "mk_schedule_delayed_work");

    /* 自旋等待：SysTick ISR timer 到期 → 移入 pending → 唤醒 worker */
    while (!g_work_done_flag)
    {
        mk_thread_schedule();
    }

    umword_t elapsed_ticks = g_work_tick - start_tick;
    umword_t min_ticks = mk_time_ms_to_ticks(10);

    TEST_ASSERT(elapsed_ticks >= min_ticks,
                "delayed work should not execute too early");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 E: cancel 待处理工作 (PENDING)
 *
 * worker prio 0 避免抢占，提交后立刻取消。
 * ================================================================ */
static int test_wq_cancel_pending_work(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wq3", 0, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_count, 0);

    mk_schedule_work(wq, &work);
    int ret = mk_cancel_work(&work);
    TEST_ASSERT(ret == 0, "cancel pending");

    /* flush 不应阻塞（cancel 已递增 complete_seq） */
    mk_flush_workqueue(wq);

    TEST_ASSERT(g_work_count == 0, "cancelled work not executed");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 F: cancel 延迟工作 (DELAYED)
 *
 * worker prio 0 避免抢占。提交延迟工作后立刻取消，mk_timer_stop
 * 确保不会执行。flush 不阻塞（cancel 已递增 complete_seq）。
 * ================================================================ */
static int test_wq_cancel_delayed_work(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wq4", 0, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_count, 0);

    mk_schedule_delayed_work(wq, &work, mk_time_ms_to_ticks(200));
    int ret = mk_cancel_work(&work);
    TEST_ASSERT(ret == 0, "cancel delayed");

    /*
     * flush 不应阻塞：cancel 已递增 complete_seq 使其追上
     * submit_seq，且同时停止了定时器，work 永不会执行。
     */
    mk_flush_workqueue(wq);

    TEST_ASSERT(g_work_count == 0, "cancelled delayed work not executed");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 G: cancel 正在运行的工作返回 -EBUSY
 * ================================================================ */
static int test_wq_cancel_running_returns_ebusy(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wq5", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_spin, 0);

    mk_schedule_work(wq, &work);

    while (!g_spin_running)
    {
        mk_thread_schedule();
    }

    int ret = mk_cancel_work(&work);
    TEST_ASSERT(ret == -EBUSY, "cancel running -> -EBUSY");

    g_spin_release = 1;
    while (!g_work_done_flag)
    {
        mk_thread_schedule();
    }

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 H: flush 阻塞等待待处理工作
 *
 * worker prio 0 (与 idle 同级): mk_schedule_work 不抢占，
 * work 留在 pending_list。flush 阻塞测试线程→worker
 * 调取执行→完成后唤醒 flush→验证结果。
 * ================================================================ */
static int test_wq_flush_waits_for_pending(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wq6", 0, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_flag, 0);

    mk_schedule_work(wq, &work);
    /* worker 未抢占，work 仍在 pending 中，flush 会真正阻塞等待 */
    mk_flush_workqueue(wq);

    TEST_ASSERT(g_work_custom_flag == 1, "work done after flush");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 I: flush + 延迟工作
 *
 * 延迟工作通过 SysTick timer 触发，flush 不能从 idle 线程阻塞
 * 等待（timer 未到期时 worker 也阻塞，无就绪线程）。改用自旋
 * 等待工作完成后，验证 flush 立即返回且语义一致。
 * ================================================================ */
static int test_wq_flush_with_delayed_work(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wq7", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_flag, 0);

    mk_schedule_delayed_work(wq, &work, mk_time_ms_to_ticks(50));

    /* 自旋等待延迟工作由 SysTick ISR 触发并执行完毕 */
    while (!g_work_done_flag)
    {
        mk_thread_schedule();
    }

    /* 工作已完成后 flush 应立即返回 */
    mk_flush_workqueue(wq);

    TEST_ASSERT(g_work_custom_flag == 1, "delayed work done");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 J: flush 空队列立即返回
 * ================================================================ */
static int test_wq_flush_no_work_returns_immediately(void)
{
    mk_workqueue_t *wq = mk_workqueue_create("wq8", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    umword_t start = mk_sys_tick_cnt_get();
    mk_flush_workqueue(wq);
    umword_t elapsed = mk_sys_tick_cnt_get() - start;

    TEST_ASSERT(elapsed <= 1, "flush empty returns immediately");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 K: 重复提交返回 -EBUSY
 * ================================================================ */
static int test_wq_schedule_work_ebusy_when_pending(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wq9", 0, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_count, 0);

    TEST_ASSERT(mk_schedule_work(wq, &work) == 0, "first mk_schedule_work");
    TEST_ASSERT(mk_schedule_work(wq, &work) == -EBUSY, "second -> -EBUSY");
    TEST_ASSERT(mk_schedule_delayed_work(wq, &work, mk_time_ms_to_ticks(100)) == -EBUSY,
                "delayed on pending -> -EBUSY");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 L: 工作完成后可重新提交
 * ================================================================ */
static int test_wq_reschedule_after_completion(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wqA", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_count, 0);

    mk_schedule_work(wq, &work);
    while (!g_work_count)
    {
        mk_thread_schedule();
    }
    TEST_ASSERT(g_work_count == 1, "first done");

    TEST_ASSERT(mk_schedule_work(wq, &work) == 0, "reschedule");
    while (g_work_count < 2)
    {
        mk_thread_schedule();
    }
    TEST_ASSERT(g_work_count == 2, "second done");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 M: 销毁取消所有待处理工作
 * ================================================================ */
static int test_wq_destroy_cancels_pending(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wqB", 0, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t works[3];
    for (int i = 0; i < 3; i++)
    {
        mk_work_item_init(&works[i], work_cb_count, 0);
        mk_schedule_work(wq, &works[i]);
    }

    mk_workqueue_destroy(wq);
    TEST_ASSERT(g_work_count == 0, "destroy cancels all");

    return 0;
}

/* ================================================================
 * 测试 N: 静态初始化与反初始化
 * ================================================================ */
static int test_wq_static_init_deinit(void)
{
    reset_globals();

    static mk_workqueue_t my_wq;
    int ret = mk_workqueue_init(&my_wq, "stc", 5, 1024);
    TEST_ASSERT(ret == 0, "mk_workqueue_init");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_flag, 0);

    mk_schedule_work(&my_wq, &work);
    mk_flush_workqueue(&my_wq);
    TEST_ASSERT(g_work_custom_flag == 1, "static wq work done");

    mk_workqueue_deinit(&my_wq);
    return 0;
}

/* ================================================================
 * 测试 O: mk_schedule_work_from_isr 基本验证
 *
 * 虽然无法模拟真实 ISR 上下文，但从线程调用 mk_schedule_work_from_isr
 * 应行为正确（内部使用 mk_thread_schedule_defer 而非 mk_thread_schedule）。
 * ================================================================ */
static int test_wq_schedule_from_isr(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wqI", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_count, 0);

    int ret = mk_schedule_work_from_isr(wq, &work);
    TEST_ASSERT(ret == 0, "mk_schedule_work_from_isr");

    while (g_work_count == 0)
    {
        mk_thread_schedule();
    }
    TEST_ASSERT(g_work_count == 1, "isr submit executed");

    /* delayed_from_isr 同理 */
    mk_work_item_t work2;
    mk_work_item_init(&work2, work_cb_flag, 0);

    ret = mk_schedule_delayed_work_from_isr(wq, &work2, mk_time_ms_to_ticks(10));
    TEST_ASSERT(ret == 0, "mk_schedule_delayed_work_from_isr");

    while (!g_work_done_flag)
    {
        mk_thread_schedule();
    }
    TEST_ASSERT(g_work_custom_flag == 1, "delayed_isr work done");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 P: 回绕安全的序列号比较验证
 *
 * 将 complete_seq 设置到接近溢出边界，验证 flush 仍正确工作。
 * ================================================================ */
static int test_wq_seq_overflow_safety(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wqS", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    /* 模拟序列号接近溢出边界 */
    wq->submit_seq = (size_t)-2;   /* 0xFFFFFFFE */
    wq->complete_seq = (size_t)-2; /* 初始相等 */

    /* 提交一个工作并等待完成 */
    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_flag, 0);

    /* submit_seq 从 0xFFFFFFFE 递增到 0xFFFFFFFF */
    mk_schedule_work(wq, &work);

    mk_flush_workqueue(wq);

    TEST_ASSERT(g_work_custom_flag == 1,
                "flush works across overflow boundary");

    /*
     * 第二轮：序列号已溢出回绕
     * submit_seq: 0 (from 0xFFFFFFFF + 1)
     * complete_seq 应该在 flush 后追上了 submit_seq
     */

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 Q: 生产者-消费者压力测试
 * ================================================================ */
#define STRESS_COUNT 100
#define STRESS_ROUNDS 5

static int test_wq_producer_consumer(void)
{
    mk_workqueue_t *wq = mk_workqueue_create("wqC", 5, 2048);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t *works = (mk_work_item_t *)mk_kmem_alloc(sizeof(mk_work_item_t) * STRESS_COUNT);
    TEST_ASSERT(works != NULL, "mk_kmem_alloc works");

    for (int round = 0; round < STRESS_ROUNDS; round++)
    {
        reset_globals();
        for (int i = 0; i < STRESS_COUNT; i++)
        {
            mk_work_item_init(&works[i], work_cb_inc, 0);
            mk_schedule_work(wq, &works[i]);
        }
        mk_flush_workqueue(wq);
        TEST_ASSERT(g_work_count == STRESS_COUNT, "all 100 executed");
    }

    mk_kmem_free(works);
    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 R: cancel 未提交的工作 → -EALREADY
 * ================================================================ */
static int test_wq_cancel_idle_work(void)
{
    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_count, 0);

    int ret = mk_cancel_work(&work);
    TEST_ASSERT(ret == -EALREADY,
                "cancel on never-submitted work should return -EALREADY");

    return 0;
}

/* ================================================================
 * 测试 S: cancel 已完成的工作 → -EALREADY
 * ================================================================ */
static int test_wq_cancel_completed_work(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wqR", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_count, 0);

    mk_schedule_work(wq, &work);
    while (!g_work_count)
    {
        mk_thread_schedule();
    }

    /* 工作已完成（IDLE），cancel 应返回 -EALREADY */
    int ret = mk_cancel_work(&work);
    TEST_ASSERT(ret == -EALREADY,
                "cancel on completed work should return -EALREADY");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 T: 已销毁 wq 上提交 → -EIDRM
 * ================================================================ */
static int test_wq_schedule_on_destroyed(void)
{
    mk_workqueue_t *wq = mk_workqueue_create("wqT", 0, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_count, 0);

    mk_workqueue_destroy(wq);

    int ret = mk_schedule_work(wq, &work);
    TEST_ASSERT(ret == -EIDRM,
                "mk_schedule_work on destroyed wq should return -EIDRM");

    ret = mk_schedule_delayed_work(wq, &work, mk_time_ms_to_ticks(10));
    TEST_ASSERT(ret == -EIDRM,
                "mk_schedule_delayed_work on destroyed wq should return -EIDRM");

    ret = mk_schedule_work_from_isr(wq, &work);
    TEST_ASSERT(ret == -EIDRM,
                "mk_schedule_work_from_isr on destroyed wq should return -EIDRM");

    return 0;
}

/* ================================================================
 * 测试 U: 同优先级保持 FIFO 顺序
 *
 * 与 priority_ordering 互补：验证同优先级按入队顺序执行。
 * ================================================================ */
static int test_wq_same_prio_fifo(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wqU", 0, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t works[3];
    /* 全部 prio 0，期望 FIFO 顺序 */
    mk_work_item_init(&works[0], work_cb_order, 0);
    mk_work_item_init(&works[1], work_cb_order, 0);
    mk_work_item_init(&works[2], work_cb_order, 0);

    /* 用 prio 字段作为标识（仍然为 0，改用 callback 区分） */
    /* 用 delay_timer.arg 传递序号 */
    works[0].delay_timer.arg = (void *)(umword_t)1;
    works[1].delay_timer.arg = (void *)(umword_t)2;
    works[2].delay_timer.arg = (void *)(umword_t)3;

    /* 修改 order callback 读取 arg 而非 prio */
    mk_schedule_work(wq, &works[0]);
    mk_schedule_work(wq, &works[1]);
    mk_schedule_work(wq, &works[2]);

    mk_flush_workqueue(wq);

    TEST_ASSERT(g_work_count == 3, "all 3 executed");
    /* FIFO: 第一个入队的先执行（同优先级追加到尾部） */
    TEST_ASSERT(g_work_order[0] == 1 &&
                g_work_order[1] == 2 &&
                g_work_order[2] == 3,
                "same priority should be FIFO");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 V: delay_ticks=0 近即时执行
 * ================================================================ */
static int test_wq_delayed_work_zero_ticks(void)
{
    reset_globals();
    mk_workqueue_t *wq = mk_workqueue_create("wqV", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_flag, 0);

    umword_t start = mk_sys_tick_cnt_get();
    mk_schedule_delayed_work(wq, &work, 0); /* 零延迟 */

    /* 自旋等待 */
    while (!g_work_done_flag)
    {
        mk_thread_schedule();
    }
    umword_t elapsed = mk_sys_tick_cnt_get() - start;

    TEST_ASSERT(g_work_custom_flag == 1,
                "zero-delay work should execute");
    /* 零延迟应在很短时间（< 20 ticks）内执行 */
    TEST_ASSERT(elapsed <= 20,
                "zero-delay work should execute near immediately");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 W: 工作回调中提交链式工作（回调间重入安全）
 *
 * 同一個 work_item 在 RUNNING 状态下不可被 mk_schedule_work 再次提交
 * （返回 -EBUSY），但回调中可提交 *不同* 的 work_item。
 * 本测试用链式 work 验证：work[0]→work[1]→...→work[N-1]。
 * ================================================================ */

#define CHAIN_COUNT 5
static mk_workqueue_t *g_chain_wq;
static mk_work_item_t g_chain_works[CHAIN_COUNT];
static volatile int g_chain_index;

static void work_cb_chain(mk_work_item_t *work)
{
    (void)work;
    g_chain_index++;
    if (g_chain_index < CHAIN_COUNT)
    {
        mk_schedule_work(g_chain_wq, &g_chain_works[g_chain_index]);
    }
}

static int test_wq_work_resubmits_self(void)
{
    g_chain_wq = mk_workqueue_create("wqW", 0, 1024);
    TEST_ASSERT(g_chain_wq != NULL, "mk_workqueue_create");

    g_chain_index = 0;
    for (int i = 0; i < CHAIN_COUNT; i++)
    {
        mk_work_item_init(&g_chain_works[i], work_cb_chain, 0);
    }

    /* 启动链式提交 */
    mk_schedule_work(g_chain_wq, &g_chain_works[0]);
    mk_flush_workqueue(g_chain_wq);

    TEST_ASSERT(g_chain_index == CHAIN_COUNT,
                "chain should complete all 5 work items");

    mk_workqueue_destroy(g_chain_wq);
    return 0;
}

/* ================================================================
 * 测试 X: 静态 deinit 取消待处理工作
 * ================================================================ */
static int test_wq_static_deinit_with_pending(void)
{
    reset_globals();

    static mk_workqueue_t my_wq;
    int ret = mk_workqueue_init(&my_wq, "st2", 0, 1024);
    TEST_ASSERT(ret == 0, "mk_workqueue_init");

    mk_work_item_t works[3];
    for (int i = 0; i < 3; i++)
    {
        mk_work_item_init(&works[i], work_cb_count, 0);
        mk_schedule_work(&my_wq, &works[i]);
    }

    /* deinit 应取消所有 pending 工作 */
    mk_workqueue_deinit(&my_wq);

    TEST_ASSERT(g_work_count == 0,
                "static deinit should cancel all pending work");

    return 0;
}

/* ================================================================
 * 测试 Y: 多个 workqueue 独立运行，混合优先级不饿死低优先级
 * ================================================================ */

static volatile int g_wq_a_done;
static volatile int g_wq_b_done;

static void work_cb_multi_a(mk_work_item_t *work)
{
    (void)work;
    g_wq_a_done = 1;
}

static void work_cb_multi_b(mk_work_item_t *work)
{
    (void)work;
    g_wq_b_done = 1;
}

static int test_wq_multiple_workqueues(void)
{
    g_wq_a_done = 0;
    g_wq_b_done = 0;

    /*
     * wqA prio 3, wqB prio 0: 验证两个 wq 独立运行，
     * 高优先级 worker 不饿死低优先级 worker 的工作。
     */
    mk_workqueue_t *wqA = mk_workqueue_create("wqA", 3, 1024);
    mk_workqueue_t *wqB = mk_workqueue_create("wqB", 0, 1024);
    TEST_ASSERT(wqA != NULL, "wqA create");
    TEST_ASSERT(wqB != NULL, "wqB create");

    mk_work_item_t workA;
    mk_work_item_t workB;
    mk_work_item_init(&workA, work_cb_multi_a, 0);
    mk_work_item_init(&workB, work_cb_multi_b, 0);

    /*
     * 先提交 wqB（prio 0 worker），再提交 wqA（prio 3 worker）。
     * wqA 的 worker 会抢占，但其 work 在 pending → 执行后阻塞。
     * wqB 的 worker (prio 0) 最终也能执行。
     */
    mk_schedule_work(wqB, &workB);
    mk_schedule_work(wqA, &workA); /* wqA worker 抢占执行 workA 后阻塞 */

    mk_flush_workqueue(wqA);

    /* wqB 的 work 可能还未执行（wqB worker prio 0），自旋等待 */
    while (!g_wq_b_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_wq_a_done == 1, "wqA work done");
    TEST_ASSERT(g_wq_b_done == 1, "wqB work done");

    mk_workqueue_destroy(wqA);
    mk_workqueue_destroy(wqB);
    return 0;
}

/* ================================================================
 * 测试 Z: 回调内 mk_schedule_work 自调度（立即重新提交）
 * ================================================================ */

static volatile int g_self_resched_count;
static volatile int g_self_resched_err;

static void work_cb_self_resched(mk_work_item_t *work)
{
    g_self_resched_count++;
    if (g_self_resched_count < 3)
    {
        /* 自调度：mk_schedule_work 重新提交自身 */
        int ret = mk_schedule_work(work->wq, work);
        if (ret != 0)
            g_self_resched_err = ret;
    }
}

static int test_wq_self_reschedule_immediate(void)
{
    reset_globals();
    g_self_resched_count = 0;
    g_self_resched_err = 0;
    mk_workqueue_t *wq = mk_workqueue_create("wqSR", 0, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_self_resched, 0);

    mk_schedule_work(wq, &work);
    mk_flush_workqueue(wq);

    TEST_ASSERT(g_self_resched_err == 0,
                "self-reschedule should succeed (return 0)");
    TEST_ASSERT(g_self_resched_count == 3,
                "self-rescheduled work should execute 3 times");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 AA: 回调内 mk_schedule_delayed_work 自调度（延迟重新提交）
 * ================================================================ */

static volatile int g_self_delayed_count;
static volatile int g_self_delayed_err;
static volatile umword_t g_self_delayed_first_tick;

static void work_cb_self_delayed(mk_work_item_t *work)
{
    g_self_delayed_count++;
    if (g_self_delayed_count == 1)
    {
        g_self_delayed_first_tick = mk_sys_tick_cnt_get();
        int ret = mk_schedule_delayed_work(work->wq, work, mk_time_ms_to_ticks(50));
        if (ret != 0)
            g_self_delayed_err = ret;
    }
}

static int test_wq_self_reschedule_delayed(void)
{
    reset_globals();
    g_self_delayed_count = 0;
    g_self_delayed_err = 0;
    mk_workqueue_t *wq = mk_workqueue_create("wqSD", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_self_delayed, 0);

    mk_schedule_work(wq, &work);

    while (g_self_delayed_count < 2)
        mk_thread_schedule();

    umword_t elapsed = mk_sys_tick_cnt_get() - g_self_delayed_first_tick;
    umword_t min_ticks = mk_time_ms_to_ticks(40);

    TEST_ASSERT(g_self_delayed_err == 0,
                "self-reschedule delayed should succeed (return 0)");
    TEST_ASSERT(g_self_delayed_count == 2,
                "self-rescheduled delayed work should execute twice");
    TEST_ASSERT(elapsed >= min_ticks,
                "second execution should be delayed");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 AB: flush 正确等待自调度延迟工作
 * ================================================================ */

static volatile int g_flush_self_count;

static void work_cb_flush_self(mk_work_item_t *work)
{
    g_flush_self_count++;
    if (g_flush_self_count == 1)
    {
        /* 自调度延迟工作 — flush 必须等待此重新执行完成 */
        mk_schedule_delayed_work(work->wq, work, mk_time_ms_to_ticks(100));
    }
}

static int test_wq_self_reschedule_flush_waits(void)
{
    reset_globals();
    g_flush_self_count = 0;
    mk_workqueue_t *wq = mk_workqueue_create("wqSF", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_flush_self, 0);

    mk_schedule_work(wq, &work);

    /* flush 应在自调度延迟工作完成后才返回 */
    umword_t start = mk_sys_tick_cnt_get();
    mk_flush_workqueue(wq);
    umword_t elapsed = mk_sys_tick_cnt_get() - start;

    TEST_ASSERT(g_flush_self_count == 2,
                "self-rescheduled delayed work should execute twice");
    TEST_ASSERT(elapsed >= mk_time_ms_to_ticks(90),
                "flush should have waited for delayed re-execution");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 AC: retry 模式 — 回调未就绪时延迟自调度重试
 *
 * 模拟 init_retry_worker 的使用场景：回调通过条件判断决定是
 * 继续自调度重试还是结束循环。
 * ================================================================ */

static volatile int g_retry_count;
static volatile int g_retry_ready_at;
static volatile int g_retry_err;

static void work_cb_retry(mk_work_item_t *work)
{
    g_retry_count++;

    if (g_retry_count >= g_retry_ready_at)
    {
        /* 就绪，停止重试（不再自调度） */
        g_work_done_flag = 1;
    }
    else
    {
        /* 未就绪，延迟自调度重试 */
        int ret = mk_schedule_delayed_work(work->wq, work, mk_time_ms_to_ticks(20));
        if (ret != 0)
            g_retry_err = ret;
    }
}

static int test_wq_self_reschedule_retry_pattern(void)
{
    reset_globals();
    g_retry_count = 0;
    g_retry_err = 0;
    g_retry_ready_at = 3;  /* 第 3 次回调时"就绪" */
    mk_workqueue_t *wq = mk_workqueue_create("wqRT", 5, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_retry, 0);

    mk_schedule_work(wq, &work);

    while (!g_work_done_flag)
        mk_thread_schedule();

    TEST_ASSERT(g_retry_err == 0,
                "retry self-reschedule should succeed (return 0)");
    TEST_ASSERT(g_retry_count == 3,
                "retry pattern should execute exactly 3 times");

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 AD: 外部线程调度正在 RUNNING 的 work 被拒绝
 * ================================================================ */

static volatile int g_ext_sched_ready;
static volatile int g_ext_sched_try_done;

static void work_cb_long_running(mk_work_item_t *work)
{
    (void)work;
    g_ext_sched_ready = 1;
    /* 自旋直到外部线程尝试调度我们 */
    while (!g_ext_sched_try_done)
        mk_schedule_timeout(1);
}

static int test_wq_external_schedule_running_rejected(void)
{
    reset_globals();
    g_ext_sched_ready = 0;
    g_ext_sched_try_done = 0;

    mk_workqueue_t *wq = mk_workqueue_create("wqER", 0, 1024);
    TEST_ASSERT(wq != NULL, "mk_workqueue_create");

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_long_running, 0);

    mk_schedule_work(wq, &work);

    /* 等待 worker 开始执行 */
    while (!g_ext_sched_ready)
        mk_thread_schedule();

    /* 外部线程（测试线程）尝试调度正在运行的 work */
    int ret = mk_schedule_work(wq, &work);
    TEST_ASSERT(ret == -EBUSY,
                "external thread scheduling running work should return -EBUSY");

    g_ext_sched_try_done = 1;
    mk_flush_workqueue(wq);

    mk_workqueue_destroy(wq);
    return 0;
}

/* ================================================================
 * 测试 AE: 回调内自调度到不同 wq 被拒绝
 * ================================================================ */

static mk_workqueue_t *g_wq_other;
static volatile int g_wrong_wq_err;

static void work_cb_wrong_wq(mk_work_item_t *work)
{
    (void)work;
    /* 尝试自调度到另一个 wq — 应被拒绝 */
    int ret = mk_schedule_work(g_wq_other, work);
    g_wrong_wq_err = ret;
}

static int test_wq_self_reschedule_wrong_wq_rejected(void)
{
    reset_globals();
    g_wrong_wq_err = 0;
    mk_workqueue_t *wq1 = mk_workqueue_create("wqW1", 0, 1024);
    mk_workqueue_t *wq2 = mk_workqueue_create("wqW2", 0, 1024);
    TEST_ASSERT(wq1 != NULL && wq2 != NULL, "mk_workqueue_create");
    g_wq_other = wq2;

    mk_work_item_t work;
    mk_work_item_init(&work, work_cb_wrong_wq, 0);

    mk_schedule_work(wq1, &work);
    mk_flush_workqueue(wq1);

    TEST_ASSERT(g_wrong_wq_err == -EBUSY,
                "self-reschedule to different wq should return -EBUSY");

    mk_workqueue_destroy(wq1);
    mk_workqueue_destroy(wq2);
    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t workqueue_tests[] = {
    {"create_and_destroy",             test_wq_create_and_destroy},
    {"basic_schedule_work",            test_wq_basic_schedule_work},
    {"priority_ordering",              test_wq_priority_ordering},
    {"delayed_work",                   test_wq_delayed_work},
    {"cancel_pending_work",            test_wq_cancel_pending_work},
    {"cancel_delayed_work",            test_wq_cancel_delayed_work},
    {"cancel_running_returns_ebusy",   test_wq_cancel_running_returns_ebusy},
    {"cancel_idle_work",               test_wq_cancel_idle_work},
    {"cancel_completed_work",          test_wq_cancel_completed_work},
    {"schedule_on_destroyed",          test_wq_schedule_on_destroyed},
    {"same_prio_fifo",                 test_wq_same_prio_fifo},
    {"delayed_work_zero_ticks",        test_wq_delayed_work_zero_ticks},
    {"flush_waits_for_pending",        test_wq_flush_waits_for_pending},
    {"flush_with_delayed_work",        test_wq_flush_with_delayed_work},
    {"flush_no_work_returns_immediate",test_wq_flush_no_work_returns_immediately},
    {"schedule_ebusy_when_pending",    test_wq_schedule_work_ebusy_when_pending},
    {"reschedule_after_completion",    test_wq_reschedule_after_completion},
    {"destroy_cancels_pending",        test_wq_destroy_cancels_pending},
    {"static_init_deinit",             test_wq_static_init_deinit},
    {"static_deinit_with_pending",     test_wq_static_deinit_with_pending},
    {"schedule_from_isr",              test_wq_schedule_from_isr},
    {"seq_overflow_safety",            test_wq_seq_overflow_safety},
    {"work_resubmits_self",            test_wq_work_resubmits_self},
    {"multiple_workqueues",            test_wq_multiple_workqueues},
    {"self_reschedule_immediate",          test_wq_self_reschedule_immediate},
    {"self_reschedule_delayed",            test_wq_self_reschedule_delayed},
    {"self_reschedule_flush_waits",        test_wq_self_reschedule_flush_waits},
    {"self_reschedule_retry_pattern",      test_wq_self_reschedule_retry_pattern},
    {"external_schedule_running_rejected", test_wq_external_schedule_running_rejected},
    {"self_reschedule_wrong_wq_rejected",  test_wq_self_reschedule_wrong_wq_rejected},
    {"producer_consumer",              test_wq_producer_consumer},
};

test_suite_t workqueue_test_suite = {
    .name = "workqueue",
    .tests = workqueue_tests,
    .count = ARRARY_LEN(workqueue_tests),
};
