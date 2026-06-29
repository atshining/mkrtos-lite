/**
 * @file test_mq.c
 * @author ATShining (1358745329@qq.com)
 * @brief 消息队列测试套件 — 环形 FIFO，定长消息，超时、多线程、静态初始化
 * @version 0.4
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 消息队列 v0.4 基于环形 FIFO：
 * - 创建时指定固定 msg_size，消息传递始终为 msg_size 字节。
 * - O(1) 收发，零碎片，零消息头开销。
 * - 不再有 -EMSGSIZE 错误、不再有截断逻辑。
 * - msg_size 必须 > 0，收发数据必须为 msg_size 字节。
 */
#include <test.h>
#include <message_queue.h>
#include <sync_name.h>
#include <thread.h>
#include <kmem.h>
#include <arch.h>
#include <cpulock.h>
#include <scheduler.h>
#include <asm/thread_arch.h>
#include <err.h>
#include <string.h>

/* ================================================================
 * 测试 A: 基本发送与接收
 * ================================================================ */
static int test_mq_basic_send_recv(void)
{
    mk_message_queue_t *mq = mk_mq_create(10, 10);
    TEST_ASSERT(mq != NULL, "mk_mq_create should succeed");
    TEST_ASSERT(mk_mq_get_count(mq) == 0, "initial count should be 0");

    const char data[10] = "Hello MQ!";
    int ret = mk_mq_send(mq, data);
    TEST_ASSERT(ret == 0, "mk_mq_send should succeed");
    TEST_ASSERT(mk_mq_get_count(mq) == 1, "count should be 1 after send");

    char buf[10];
    ssize_t rlen = mk_mq_recv(mq, buf);
    TEST_ASSERT(rlen == 10, "recv should return msg_size (10)");
    TEST_ASSERT(mk_mq_get_count(mq) == 0, "count should be 0 after recv");

    for (size_t i = 0; i < 10; i++)
    {
        TEST_ASSERT(buf[i] == data[i], "received data should match sent data");
    }

    mk_mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 B: 多条消息 (FIFO 顺序验证)
 * ================================================================ */
static int test_mq_multi_msgs(void)
{
    mk_message_queue_t *mq = mk_mq_create(10, sizeof(int));
    TEST_ASSERT(mq != NULL, "mk_mq_create should succeed");

    int msgs[] = {100, 200, 300, 400, 500};

    for (int i = 0; i < 5; i++)
    {
        int ret = mk_mq_send(mq, &msgs[i]);
        TEST_ASSERT(ret == 0, "each send should succeed");
    }
    TEST_ASSERT(mk_mq_get_count(mq) == 5, "count should be 5 after 5 sends");

    for (int i = 0; i < 5; i++)
    {
        int val;
        ssize_t rlen = mk_mq_recv(mq, &val);
        TEST_ASSERT(rlen == (ssize_t)sizeof(int), "recv should return msg_size");
        TEST_ASSERT(val == msgs[i], "FIFO: data should match");
    }
    TEST_ASSERT(mk_mq_get_count(mq) == 0, "count should be 0 after all recvs");

    mk_mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 C: 发送者阻塞，接收者唤醒
 * ================================================================ */

static mk_message_queue_t *g_full_mq;
static volatile int g_sender_result;
static volatile int g_sender_done;
static int g_send_data = 0xDEAD;

static void full_sender_entry(void *arg)
{
    (void)arg;
    int ret = mk_mq_send_timeout(g_full_mq, &g_send_data, 1000);
    g_sender_result = ret;
    g_sender_done = 1;
}

static int test_mq_send_block(void)
{
    mk_thread_t *sender;
    int v1 = 0xAAA, v2 = 0xBBB;

    g_full_mq = mk_mq_create(2, sizeof(int));
    TEST_ASSERT(g_full_mq != NULL, "mk_mq_create should succeed");

    TEST_ASSERT(mk_mq_send(g_full_mq, &v1) == 0, "first send");
    TEST_ASSERT(mk_mq_send(g_full_mq, &v2) == 0, "second send");
    TEST_ASSERT(mk_mq_get_count(g_full_mq) == 2, "count should be 2 (full)");

    g_sender_result = 999;
    g_sender_done = 0;
    sender = mk_thread_create_run(2048, 2, full_sender_entry, NULL);
    TEST_ASSERT(sender != NULL, "sender thread creation");

    for (volatile int i = 0; i < 10000; i++)
    {
        __asm__ volatile("nop");
    }
    TEST_ASSERT(g_sender_done == 0, "sender should be blocked");

    int buf;
    ssize_t rlen = mk_mq_recv(g_full_mq, &buf);
    TEST_ASSERT(rlen == (ssize_t)sizeof(int), "should receive msg_size bytes");

    while (!g_sender_done)
    {
        mk_thread_schedule();
    }
    TEST_ASSERT(g_sender_result == 0, "sender should succeed after space freed");
    TEST_ASSERT(mk_mq_get_count(g_full_mq) == 2, "queue should have 2 msgs again");

    mk_mq_destroy(g_full_mq);
    return 0;
}

/* ================================================================
 * 测试 D: 接收超时
 * ================================================================ */

static volatile int g_recv_timeout_done;
static volatile ssize_t g_recv_timeout_result;
static volatile umword_t g_recv_timeout_elapsed;

static void recv_timeout_entry(void *arg)
{
    mk_message_queue_t *mq = (mk_message_queue_t *)arg;
    umword_t start = mk_sys_tick_cnt_get();
    int buf;
    ssize_t ret = mk_mq_recv_timeout(mq, &buf, 100);
    umword_t end = mk_sys_tick_cnt_get();

    g_recv_timeout_result = ret;
    g_recv_timeout_elapsed = end - start;
    g_recv_timeout_done = 1;
}

static int test_mq_recv_timeout(void)
{
    mk_thread_t *recver;
    mk_message_queue_t *mq = mk_mq_create(5, sizeof(int));
    TEST_ASSERT(mq != NULL, "mk_mq_create should succeed");

    g_recv_timeout_done = 0;

    recver = mk_thread_create_run(2048, 2, recv_timeout_entry, mq);
    TEST_ASSERT(recver != NULL, "receiver thread creation");

    while (!g_recv_timeout_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_recv_timeout_result == -ETIMEDOUT,
                "recv_timeout on empty queue should return -ETIMEDOUT");
    TEST_ASSERT(g_recv_timeout_elapsed >= 40,
                "timeout should take at least ~40 ticks");
    TEST_ASSERT(g_recv_timeout_elapsed <= 200,
                "timeout should not take more than ~200 ticks");
    TEST_ASSERT(mk_mq_get_count(mq) == 0, "count should still be 0 after timeout");

    mk_mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 E: 发送超时
 * ================================================================ */

static volatile int g_send_timeout_result;

static void send_timeout_entry(void *arg)
{
    (void)arg;
    int val = 0xBEEF;
    int ret = mk_mq_send_timeout(g_full_mq, &val, 100);
    g_send_timeout_result = ret;
    g_sender_done = 1;
}

static int test_mq_send_timeout(void)
{
    mk_thread_t *sender;
    int val = 0xF00D;

    g_full_mq = mk_mq_create(1, sizeof(int));
    TEST_ASSERT(g_full_mq != NULL, "mk_mq_create should succeed");

    TEST_ASSERT(mk_mq_send(g_full_mq, &val) == 0, "fill queue");

    g_send_timeout_result = 999;
    g_sender_done = 0;

    sender = mk_thread_create_run(2048, 2, send_timeout_entry, NULL);
    TEST_ASSERT(sender != NULL, "sender thread creation");

    while (!g_sender_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_send_timeout_result == -ETIMEDOUT,
                "send_timeout on full queue should return -ETIMEDOUT");
    TEST_ASSERT(mk_mq_get_count(g_full_mq) == 1,
                "count should still be 1 after send timeout");

    mk_mq_destroy(g_full_mq);
    return 0;
}

/* ================================================================
 * 测试 F: try_send 非阻塞
 * ================================================================ */
static int test_mq_try_send(void)
{
    mk_message_queue_t *mq = mk_mq_create(2, sizeof(int));
    TEST_ASSERT(mq != NULL, "mk_mq_create should succeed");

    int v1 = 1, v2 = 2, v3 = 3;

    TEST_ASSERT(mk_mq_try_send(mq, &v1) == 0, "first try_send");
    TEST_ASSERT(mk_mq_try_send(mq, &v2) == 0, "second try_send");

    /* 队列满 */
    int ret = mk_mq_try_send(mq, &v3);
    TEST_ASSERT(ret == -EAGAIN, "try_send on full queue should return -EAGAIN");
    TEST_ASSERT(mk_mq_get_count(mq) == 2, "count should still be 2");

    int buf;
    mk_mq_recv(mq, &buf);
    ret = mk_mq_try_send(mq, &v3);
    TEST_ASSERT(ret == 0, "try_send after recv should succeed");

    mk_mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 G: 发送唤醒等待的接收者
 * ================================================================ */

static mk_message_queue_t *g_wake_mq;
static volatile int g_recver_got_data;
static volatile ssize_t g_recver_size;

static void recver_entry(void *arg)
{
    (void)arg;
    int buf;
    ssize_t ret = mk_mq_recv(g_wake_mq, &buf);
    if (ret > 0)
    {
        g_recver_got_data = 1;
        g_recver_size = ret;
    }
    g_recv_timeout_done = 1;
}

static int test_mq_send_wakes_recver(void)
{
    mk_thread_t *recver;

    g_wake_mq = mk_mq_create(5, sizeof(int));
    TEST_ASSERT(g_wake_mq != NULL, "mk_mq_create should succeed");

    g_recver_got_data = 0;
    g_recv_timeout_done = 0;

    recver = mk_thread_create_run(2048, 2, recver_entry, NULL);
    TEST_ASSERT(recver != NULL, "recver thread creation");

    for (volatile int i = 0; i < 10000; i++)
    {
        __asm__ volatile("nop");
    }

    int val = 42;
    int ret = mk_mq_send(g_wake_mq, &val);
    TEST_ASSERT(ret == 0, "send should succeed");

    while (!g_recv_timeout_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_recver_got_data == 1, "recver should have received data");
    TEST_ASSERT(g_recver_size == (ssize_t)sizeof(int),
                "recver should receive msg_size bytes");
    TEST_ASSERT(mk_mq_get_count(g_wake_mq) == 0, "queue should be empty");

    mk_mq_destroy(g_wake_mq);
    return 0;
}

/* ================================================================
 * 测试 H: 大数据块
 * ================================================================ */
static int test_mq_large_data(void)
{
    mk_message_queue_t *mq = mk_mq_create(5, 256);
    TEST_ASSERT(mq != NULL, "mk_mq_create should succeed");

    static uint8_t send_buf[256];
    for (int i = 0; i < 256; i++)
    {
        send_buf[i] = (uint8_t)(i & 0xFF);
    }

    int ret = mk_mq_send(mq, send_buf);
    TEST_ASSERT(ret == 0, "large send should succeed");
    TEST_ASSERT(mk_mq_get_count(mq) == 1, "count should be 1");

    static uint8_t recv_buf[256];
    ssize_t rlen = mk_mq_recv(mq, recv_buf);
    TEST_ASSERT(rlen == 256, "large recv should return 256 bytes");
    TEST_ASSERT(mk_mq_get_count(mq) == 0, "count should be 0");

    for (int i = 0; i < 256; i++)
    {
        TEST_ASSERT(recv_buf[i] == send_buf[i], "each byte should match");
    }

    mk_mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 J: 销毁队列唤醒接收者
 * ================================================================ */

static volatile int g_destroy_recver_result;

static void destroy_recver_entry(void *arg)
{
    (void)arg;
    int buf;
    ssize_t ret = mk_mq_recv(g_wake_mq, &buf);
    g_destroy_recver_result = (int)ret;
    g_recv_timeout_done = 1;
}

static int test_mq_destroy_wake_recver(void)
{
    mk_thread_t *recver;

    g_wake_mq = mk_mq_create(5, sizeof(int));
    TEST_ASSERT(g_wake_mq != NULL, "mk_mq_create should succeed");

    g_destroy_recver_result = 999;
    g_recv_timeout_done = 0;

    recver = mk_thread_create_run(2048, 2, destroy_recver_entry, NULL);
    TEST_ASSERT(recver != NULL, "recver thread creation");

    for (volatile int i = 0; i < 10000; i++)
    {
        __asm__ volatile("nop");
    }

    mk_mq_destroy(g_wake_mq);

    while (!g_recv_timeout_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_destroy_recver_result == -EIDRM,
                "recver woken by destroy should receive -EIDRM");

    return 0;
}

/* ================================================================
 * 测试 K: 销毁队列唤醒发送者
 * ================================================================ */

static volatile int g_destroy_sender_result;

static void destroy_sender_entry(void *arg)
{
    (void)arg;
    int val = 0xCAFE;
    int ret = mk_mq_send(g_full_mq, &val);
    g_destroy_sender_result = ret;
    g_sender_done = 1;
}

static int test_mq_destroy_wake_sender(void)
{
    mk_thread_t *sender;
    int val = 0xBABE;

    g_full_mq = mk_mq_create(1, sizeof(int));
    TEST_ASSERT(g_full_mq != NULL, "mk_mq_create should succeed");

    mk_mq_send(g_full_mq, &val);
    TEST_ASSERT(mk_mq_get_count(g_full_mq) == 1, "queue should be full");

    g_destroy_sender_result = 999;
    g_sender_done = 0;

    sender = mk_thread_create_run(2048, 2, destroy_sender_entry, NULL);
    TEST_ASSERT(sender != NULL, "sender thread creation");

    for (volatile int i = 0; i < 10000; i++)
    {
        __asm__ volatile("nop");
    }

    mk_mq_destroy(g_full_mq);

    while (!g_sender_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_destroy_sender_result == -EIDRM,
                "sender woken by destroy should receive -EIDRM");

    return 0;
}

/* ================================================================
 * 测试 N: 多线程生产-消费
 * ================================================================ */

static mk_message_queue_t *g_pc_mq;
static volatile int g_pc_sent_count;
static volatile int g_pc_recv_count;
static volatile int g_pc_done;
static volatile int g_pc_error;
static int g_pc_expected[1000]; /* 静态存储避免栈溢出 */

static void producer_entry(void *arg)
{
    int id = (int)(umword_t)arg;
    int base = id * 500;

    for (int i = 0; i < 500; i++)
    {
        int seq = base + i;
        while (mk_mq_try_send(g_pc_mq, &seq) != 0)
        {
            mk_thread_schedule();
        }
        g_pc_sent_count++;
    }
}

static void consumer_entry(void *arg)
{
    (void)arg;
    int i;

    for (i = 0; i < 1000; i++)
    {
        g_pc_expected[i] = -1;
    }

    for (i = 0; i < 1000; i++)
    {
        int seq;
        ssize_t rlen = mk_mq_recv(g_pc_mq, &seq);
        if (rlen == (ssize_t)sizeof(int))
        {
            if (seq < 0 || seq >= 1000)
            {
                g_pc_error = 1;
                g_pc_done = 1;
                return;
            }
            g_pc_expected[seq] = 1;
            g_pc_recv_count++;
        }
    }

    for (i = 0; i < 1000; i++)
    {
        if (g_pc_expected[i] != 1)
        {
            g_pc_error = 1;
            break;
        }
    }

    g_pc_done = 1;
}

static int test_mq_producer_consumer(void)
{
    mk_thread_t *p1, *p2, *c1;
    mk_thread_t *threads[3];

    g_pc_mq = mk_mq_create(50, sizeof(int));
    TEST_ASSERT(g_pc_mq != NULL, "mk_mq_create should succeed");
    g_pc_sent_count = 0;
    g_pc_recv_count = 0;
    g_pc_done = 0;
    g_pc_error = 0;

    p1 = mk_thread_create(2048, 3);
    p2 = mk_thread_create(2048, 3);
    c1 = mk_thread_create(2048, 3);

    TEST_ASSERT(p1 != NULL, "producer 1 creation");
    TEST_ASSERT(p2 != NULL, "producer 2 creation");
    TEST_ASSERT(c1 != NULL, "consumer creation");

    thread_knl_ef_set(p1, producer_entry, (umword_t)0);
    thread_knl_ef_set(p2, producer_entry, (umword_t)1);
    thread_knl_ef_set(c1, consumer_entry, (umword_t)0);

    threads[0] = p1;
    threads[1] = p2;
    threads[2] = c1;
    batch_run_threads(threads, 3);

    while (!g_pc_done)
    {
        mk_thread_schedule();
        // cpu_sleep();
    }

    TEST_ASSERT(g_pc_error == 0, "no error during producer-consumer test");
    TEST_ASSERT(g_pc_sent_count == 1000, "all 1000 messages should be sent");
    TEST_ASSERT(g_pc_recv_count == 1000, "all 1000 messages should be received");

    mk_mq_destroy(g_pc_mq);
    return 0;
}

/* 静态内存池：5 个槽位，每槽位 16 字节 */
static uint8_t g_static_pool[5 * 16];

/* ================================================================
 * 测试 O: 静态初始化 (mk_mq_init / mk_mq_deinit)
 * ================================================================ */
static int test_mq_static_init(void)
{
    mk_message_queue_t mq;
    uint8_t data[16] = "hello";

    TEST_ASSERT(mk_mq_init(&mq, g_static_pool, sizeof(g_static_pool), 5, 16),
                "mk_mq_init should succeed");

    TEST_ASSERT(mk_mq_get_count(&mq) == 0, "initial count should be 0");

    TEST_ASSERT(mk_mq_send(&mq, data) == 0, "send on static mq");
    TEST_ASSERT(mk_mq_get_count(&mq) == 1, "count should be 1");

    uint8_t buf[16];
    ssize_t rlen = mk_mq_recv(&mq, buf);
    TEST_ASSERT(rlen == 16, "recv should return msg_size (16)");
    TEST_ASSERT(memcmp(buf, data, 16) == 0, "received data should match sent data");
    TEST_ASSERT(mk_mq_get_count(&mq) == 0, "count should be 0");

    mk_mq_deinit(&mq);
    return 0;
}

/* ================================================================
 * 测试 P: 静态 deinit 唤醒等待者
 * ================================================================ */

static mk_message_queue_t g_static_mq;
static volatile int g_static_recver_result;

static void static_recver_entry(void *arg)
{
    (void)arg;
    int buf;
    ssize_t ret = mk_mq_recv(&g_static_mq, &buf);
    g_static_recver_result = (int)ret;
    g_recv_timeout_done = 1;
}

static int test_mq_static_deinit_wake(void)
{
    mk_thread_t *recver;

    TEST_ASSERT(mk_mq_init(&g_static_mq, g_static_pool, sizeof(g_static_pool), 3,
                        sizeof(int)), "mk_mq_init should succeed");

    g_static_recver_result = 999;
    g_recv_timeout_done = 0;

    recver = mk_thread_create_run(2048, 2, static_recver_entry, NULL);
    TEST_ASSERT(recver != NULL, "recver thread creation");

    for (volatile int i = 0; i < 10000; i++)
    {
        __asm__ volatile("nop");
    }

    mk_mq_deinit(&g_static_mq);

    while (!g_recv_timeout_done)
    {
        mk_thread_schedule();
    }

    TEST_ASSERT(g_static_recver_result == -EIDRM,
                "recver woken by deinit should receive -EIDRM");

    return 0;
}

/* ================================================================
 * 测试 Q: 空闲槽位数查询
 * ================================================================ */
static int test_mq_free_slots(void)
{
    mk_message_queue_t *mq = mk_mq_create(5, sizeof(int));
    TEST_ASSERT(mq != NULL, "mk_mq_create should succeed");

    TEST_ASSERT(mk_mq_get_free_slots(mq) == 5, "all 5 slots should be free initially");

    int v1 = 1;
    mk_mq_send(mq, &v1);
    TEST_ASSERT(mk_mq_get_free_slots(mq) == 4, "4 slots after 1 send");

    int v2 = 2;
    mk_mq_send(mq, &v2);
    TEST_ASSERT(mk_mq_get_free_slots(mq) == 3, "3 slots after 2 sends");

    int buf;
    mk_mq_recv(mq, &buf);
    TEST_ASSERT(mk_mq_get_free_slots(mq) == 4, "4 slots after 1 recv");

    mk_mq_recv(mq, &buf);
    TEST_ASSERT(mk_mq_get_free_slots(mq) == 5, "all 5 slots free after all recvs");

    mk_mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 O: 命名消息队列
 * ================================================================ */

/**
 * @brief 创建命名消息队列，验证基本收发
 */
static int test_mq_named_create(void)
{
    bool_t existed = FALSE;
    mk_message_queue_t *mq = mk_mq_create_named("test_mq", 4, sizeof(int), &existed);

    TEST_ASSERT(mq != NULL, "named mq create");
    TEST_ASSERT(existed == FALSE, "newly created should not exist");
    TEST_ASSERT(mk_mq_get_count(mq) == 0, "initial count should be 0");

    /* 发送/接收消息 */
    int send_val = 42;
    int recv_val = 0;
    TEST_ASSERT(mk_mq_send(mq, &send_val) == 0, "mq send");
    TEST_ASSERT(mk_mq_get_count(mq) == 1, "count after send");
    TEST_ASSERT(mk_mq_recv(mq, &recv_val) == (ssize_t)sizeof(int), "mq recv");
    TEST_ASSERT(recv_val == 42, "data integrity");
    TEST_ASSERT(mk_mq_get_count(mq) == 0, "count after recv");

    /* 清理 */
    mk_sync_name_unregister("test_mq", MK_MESSAGE_QUEUE_KOBJ_TYPE);
    mk_mq_destroy(mq);

    return 0;
}

/**
 * @brief 同名创建消息队列返回已存在对象
 */
static int test_mq_named_reopen(void)
{
    bool_t existed = FALSE;
    mk_message_queue_t *mq1, *mq2;

    mq1 = mk_mq_create_named("test_mq2", 4, sizeof(int), &existed);
    TEST_ASSERT(mq1 != NULL, "first named mq");
    TEST_ASSERT(existed == FALSE, "should be new");

    mq2 = mk_mq_create_named("test_mq2", 99, 999, &existed);
    TEST_ASSERT(mq2 != NULL, "second named mq");
    TEST_ASSERT(existed == TRUE, "should be existing");
    TEST_ASSERT(mq1 == mq2, "same pointer");

    /* 通过 mq1 发送，mq2 接收 — 验证是同一个队列 */
    int val = 99;
    TEST_ASSERT(mk_mq_send(mq1, &val) == 0, "send via mq1");
    int buf = 0;
    TEST_ASSERT(mk_mq_recv(mq2, &buf) == (ssize_t)sizeof(int), "recv via mq2");
    TEST_ASSERT(buf == 99, "data integrity across handles");

    mk_sync_name_unregister("test_mq2", MK_MESSAGE_QUEUE_KOBJ_TYPE);
    mk_mq_destroy(mq1);

    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t mq_tests[] = {
    {"static_init", test_mq_static_init},
    {"basic_send_recv", test_mq_basic_send_recv},
    {"multi_msgs_fifo", test_mq_multi_msgs},
    {"send_block_wake", test_mq_send_block},
    {"recv_timeout", test_mq_recv_timeout},
    {"send_timeout", test_mq_send_timeout},
    {"try_send", test_mq_try_send},
    {"send_wakes_recver", test_mq_send_wakes_recver},
    {"large_data", test_mq_large_data},
    {"destroy_wake_recver", test_mq_destroy_wake_recver},
    {"destroy_wake_sender", test_mq_destroy_wake_sender},
    {"producer_consumer", test_mq_producer_consumer},
    {"free_slots", test_mq_free_slots},
    {"static_deinit_wake", test_mq_static_deinit_wake},
    {"named_create", test_mq_named_create},
    {"named_reopen", test_mq_named_reopen},
};

test_suite_t mq_test_suite = {
    .name = "message_queue",
    .tests = mq_tests,
    .count = ARRARY_LEN(mq_tests),
};
