/**
 * @file test_mq.c
 * @author ATShining (1358745329@qq.com)
 * @brief 消息队列测试套件 — 固定槽位、超时、多线程、静态初始化
 * @version 0.3
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 消息队列 v0.3 基于固定槽位内存池：
 * - 初始化时指定 msg_size，池划分为等大槽位。
 * - O(1) 分配/释放，零碎片。
 * - 发送超过 msg_size 的数据返回 -EMSGSIZE。
 */
#include <test.h>
#include <message_queue.h>
#include <thread.h>
#include <kmem.h>
#include <arch.h>
#include <cpulock.h>
#include <scheduler.h>
#include <asm/thread_arch.h>
#include <err.h>

/* ================================================================
 * 测试 A: 基本发送与接收
 * ================================================================ */
static int test_mq_basic_send_recv(void)
{
    message_queue_t *mq = mq_create(10, 32);
    TEST_ASSERT(mq != NULL, "mq_create should succeed");
    TEST_ASSERT(mq_get_count(mq) == 0, "initial count should be 0");

    const char *data = "Hello MQ!";
    size_t len = 10;
    int ret = mq_send(mq, data, len);
    TEST_ASSERT(ret == 0, "mq_send should succeed");
    TEST_ASSERT(mq_get_count(mq) == 1, "count should be 1 after send");

    char buf[32] = {0};
    ssize_t rlen = mq_recv(mq, buf, sizeof(buf));
    TEST_ASSERT(rlen == (ssize_t)len, "recv length should match sent length");
    TEST_ASSERT(mq_get_count(mq) == 0, "count should be 0 after recv");

    for (size_t i = 0; i < len; i++)
    {
        TEST_ASSERT(buf[i] == data[i], "received data should match sent data");
    }

    mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 B: 多条消息 (FIFO 顺序验证)
 * ================================================================ */
static int test_mq_multi_msgs(void)
{
    message_queue_t *mq = mq_create(10, 16);
    TEST_ASSERT(mq != NULL, "mq_create should succeed");

    const char *msgs[] = {"msg0", "msg1", "msg2", "msg3", "msg4"};
    size_t sizes[] = {4, 4, 4, 4, 4};

    for (int i = 0; i < 5; i++)
    {
        int ret = mq_send(mq, msgs[i], sizes[i]);
        TEST_ASSERT(ret == 0, "each send should succeed");
    }
    TEST_ASSERT(mq_get_count(mq) == 5, "count should be 5 after 5 sends");

    for (int i = 0; i < 5; i++)
    {
        char buf[16] = {0};
        ssize_t rlen = mq_recv(mq, buf, sizeof(buf));
        TEST_ASSERT(rlen == (ssize_t)sizes[i], "recv length should match");
        for (size_t j = 0; j < sizes[i]; j++)
        {
            TEST_ASSERT(buf[j] == msgs[i][j], "FIFO: data should match");
        }
    }
    TEST_ASSERT(mq_get_count(mq) == 0, "count should be 0 after all recvs");

    mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 C: 发送者阻塞，接收者唤醒
 * ================================================================ */

static message_queue_t *g_full_mq;
static volatile int g_sender_result;
static volatile int g_sender_done;

static void full_sender_entry(void *arg)
{
    (void)arg;
    int ret = mq_send_timeout(g_full_mq, "data", 4, 1000);
    g_sender_result = ret;
    g_sender_done = 1;
}

static int test_mq_send_block(void)
{
    thread_t *sender;

    g_full_mq = mq_create(2, 16);
    TEST_ASSERT(g_full_mq != NULL, "mq_create should succeed");

    TEST_ASSERT(mq_send(g_full_mq, "msg0", 4) == 0, "first send");
    TEST_ASSERT(mq_send(g_full_mq, "msg1", 4) == 0, "second send");
    TEST_ASSERT(mq_get_count(g_full_mq) == 2, "count should be 2 (full)");

    g_sender_result = 999;
    g_sender_done = 0;
    sender = thread_create_run(2048, 2, full_sender_entry, NULL);
    TEST_ASSERT(sender != NULL, "sender thread creation");

    for (volatile int i = 0; i < 10000; i++)
    {
        __asm__ volatile("nop");
    }
    TEST_ASSERT(g_sender_done == 0, "sender should be blocked");

    char buf[16];
    ssize_t rlen = mq_recv(g_full_mq, buf, sizeof(buf));
    TEST_ASSERT(rlen == 4, "should receive 4 bytes");

    while (!g_sender_done)
    {
        sti();
        __asm__ volatile("wfi" ::: "memory");
    }
    TEST_ASSERT(g_sender_result == 0, "sender should succeed after space freed");
    TEST_ASSERT(mq_get_count(g_full_mq) == 2, "queue should have 2 msgs again");

    mq_destroy(g_full_mq);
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
    message_queue_t *mq = (message_queue_t *)arg;
    umword_t start = sys_tick_cnt_get();
    char buf[16];
    ssize_t ret = mq_recv_timeout(mq, buf, sizeof(buf), 100);
    umword_t end = sys_tick_cnt_get();

    g_recv_timeout_result = ret;
    g_recv_timeout_elapsed = end - start;
    g_recv_timeout_done = 1;
}

static int test_mq_recv_timeout(void)
{
    thread_t *recver;
    message_queue_t *mq = mq_create(5, 16);
    TEST_ASSERT(mq != NULL, "mq_create should succeed");

    g_recv_timeout_done = 0;

    recver = thread_create_run(2048, 2, recv_timeout_entry, mq);
    TEST_ASSERT(recver != NULL, "receiver thread creation");

    while (!g_recv_timeout_done)
    {
        sti();
        __asm__ volatile("wfi" ::: "memory");
    }

    TEST_ASSERT(g_recv_timeout_result == -ETIMEDOUT,
                "recv_timeout on empty queue should return -ETIMEDOUT");
    TEST_ASSERT(g_recv_timeout_elapsed >= 50,
                "timeout should take at least ~50 ticks");
    TEST_ASSERT(g_recv_timeout_elapsed <= 200,
                "timeout should not take more than ~200 ticks");
    TEST_ASSERT(mq_get_count(mq) == 0, "count should still be 0 after timeout");

    mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 E: 发送超时
 * ================================================================ */

static volatile int g_send_timeout_result;

static void send_timeout_entry(void *arg)
{
    (void)arg;
    int ret = mq_send_timeout(g_full_mq, "data", 4, 100);
    g_send_timeout_result = ret;
    g_sender_done = 1;
}

static int test_mq_send_timeout(void)
{
    thread_t *sender;

    g_full_mq = mq_create(1, 16);
    TEST_ASSERT(g_full_mq != NULL, "mq_create should succeed");

    TEST_ASSERT(mq_send(g_full_mq, "msg0", 4) == 0, "fill queue");

    g_send_timeout_result = 999;
    g_sender_done = 0;

    sender = thread_create_run(2048, 2, send_timeout_entry, NULL);
    TEST_ASSERT(sender != NULL, "sender thread creation");

    while (!g_sender_done)
    {
        sti();
        __asm__ volatile("wfi" ::: "memory");
    }

    TEST_ASSERT(g_send_timeout_result == -ETIMEDOUT,
                "send_timeout on full queue should return -ETIMEDOUT");
    TEST_ASSERT(mq_get_count(g_full_mq) == 1,
                "count should still be 1 after send timeout");

    mq_destroy(g_full_mq);
    return 0;
}

/* ================================================================
 * 测试 F: try_send 非阻塞
 * ================================================================ */
static int test_mq_try_send(void)
{
    message_queue_t *mq = mq_create(2, 16);
    TEST_ASSERT(mq != NULL, "mq_create should succeed");

    TEST_ASSERT(mq_try_send(mq, "data1", 5) == 0, "first try_send");
    TEST_ASSERT(mq_try_send(mq, "data2", 5) == 0, "second try_send");

    /* 队列满 */
    int ret = mq_try_send(mq, "data3", 5);
    TEST_ASSERT(ret == -EAGAIN, "try_send on full queue should return -EAGAIN");
    TEST_ASSERT(mq_get_count(mq) == 2, "count should still be 2");

    char buf[16];
    mq_recv(mq, buf, sizeof(buf));
    ret = mq_try_send(mq, "data3", 5);
    TEST_ASSERT(ret == 0, "try_send after recv should succeed");

    mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 G: 发送唤醒等待的接收者
 * ================================================================ */

static message_queue_t *g_wake_mq;
static volatile int g_recver_got_data;
static volatile ssize_t g_recver_size;

static void recver_entry(void *arg)
{
    (void)arg;
    char buf[32];
    ssize_t ret = mq_recv(g_wake_mq, buf, sizeof(buf));
    if (ret > 0)
    {
        g_recver_got_data = 1;
        g_recver_size = ret;
    }
    g_recv_timeout_done = 1;
}

static int test_mq_send_wakes_recver(void)
{
    thread_t *recver;

    g_wake_mq = mq_create(5, 16);
    TEST_ASSERT(g_wake_mq != NULL, "mq_create should succeed");

    g_recver_got_data = 0;
    g_recv_timeout_done = 0;

    recver = thread_create_run(2048, 2, recver_entry, NULL);
    TEST_ASSERT(recver != NULL, "recver thread creation");

    for (volatile int i = 0; i < 10000; i++)
    {
        __asm__ volatile("nop");
    }

    int ret = mq_send(g_wake_mq, "wake!", 5);
    TEST_ASSERT(ret == 0, "send should succeed");

    while (!g_recv_timeout_done)
    {
        sti();
        __asm__ volatile("wfi" ::: "memory");
    }

    TEST_ASSERT(g_recver_got_data == 1, "recver should have received data");
    TEST_ASSERT(g_recver_size == 5, "recver should receive 5 bytes");
    TEST_ASSERT(mq_get_count(g_wake_mq) == 0, "queue should be empty");

    mq_destroy(g_wake_mq);
    return 0;
}

/* ================================================================
 * 测试 H: 大数据块
 * ================================================================ */
static int test_mq_large_data(void)
{
    message_queue_t *mq = mq_create(5, 256);
    TEST_ASSERT(mq != NULL, "mq_create should succeed");

    static uint8_t send_buf[256];
    for (int i = 0; i < 256; i++)
    {
        send_buf[i] = (uint8_t)(i & 0xFF);
    }

    int ret = mq_send(mq, send_buf, 256);
    TEST_ASSERT(ret == 0, "large send should succeed");
    TEST_ASSERT(mq_get_count(mq) == 1, "count should be 1");

    static uint8_t recv_buf[256];
    ssize_t rlen = mq_recv(mq, recv_buf, sizeof(recv_buf));
    TEST_ASSERT(rlen == 256, "large recv should return 256 bytes");
    TEST_ASSERT(mq_get_count(mq) == 0, "count should be 0");

    for (int i = 0; i < 256; i++)
    {
        TEST_ASSERT(recv_buf[i] == send_buf[i], "each byte should match");
    }

    mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 I: 接收缓冲区截断
 * ================================================================ */
static int test_mq_recv_truncate(void)
{
    message_queue_t *mq = mq_create(5, 64);
    TEST_ASSERT(mq != NULL, "mq_create should succeed");

    uint8_t send_buf[32];
    for (int i = 0; i < 32; i++)
    {
        send_buf[i] = (uint8_t)(i + 1);
    }
    mq_send(mq, send_buf, 32);

    uint8_t recv_buf[16];
    ssize_t rlen = mq_recv(mq, recv_buf, sizeof(recv_buf));
    TEST_ASSERT(rlen == 32, "recv should return original message size (32)");

    for (int i = 0; i < 16; i++)
    {
        TEST_ASSERT(recv_buf[i] == send_buf[i], "truncated data should match");
    }

    mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 J: 销毁队列唤醒接收者
 * ================================================================ */

static volatile int g_destroy_recver_result;

static void destroy_recver_entry(void *arg)
{
    (void)arg;
    char buf[16];
    ssize_t ret = mq_recv(g_wake_mq, buf, sizeof(buf));
    g_destroy_recver_result = (int)ret;
    g_recv_timeout_done = 1;
}

static int test_mq_destroy_wake_recver(void)
{
    thread_t *recver;

    g_wake_mq = mq_create(5, 16);
    TEST_ASSERT(g_wake_mq != NULL, "mq_create should succeed");

    g_destroy_recver_result = 999;
    g_recv_timeout_done = 0;

    recver = thread_create_run(2048, 2, destroy_recver_entry, NULL);
    TEST_ASSERT(recver != NULL, "recver thread creation");

    for (volatile int i = 0; i < 10000; i++)
    {
        __asm__ volatile("nop");
    }

    mq_destroy(g_wake_mq);

    while (!g_recv_timeout_done)
    {
        sti();
        __asm__ volatile("wfi" ::: "memory");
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
    int ret = mq_send(g_full_mq, "data", 4);
    g_destroy_sender_result = ret;
    g_sender_done = 1;
}

static int test_mq_destroy_wake_sender(void)
{
    thread_t *sender;

    g_full_mq = mq_create(1, 16);
    TEST_ASSERT(g_full_mq != NULL, "mq_create should succeed");

    mq_send(g_full_mq, "msg0", 4);
    TEST_ASSERT(mq_get_count(g_full_mq) == 1, "queue should be full");

    g_destroy_sender_result = 999;
    g_sender_done = 0;

    sender = thread_create_run(2048, 2, destroy_sender_entry, NULL);
    TEST_ASSERT(sender != NULL, "sender thread creation");

    for (volatile int i = 0; i < 10000; i++)
    {
        __asm__ volatile("nop");
    }

    mq_destroy(g_full_mq);

    while (!g_sender_done)
    {
        sti();
        __asm__ volatile("wfi" ::: "memory");
    }

    TEST_ASSERT(g_destroy_sender_result == -EIDRM,
                "sender woken by destroy should receive -EIDRM");

    return 0;
}

/* ================================================================
 * 测试 L: 发送数据超过 msg_size → -EMSGSIZE
 * ================================================================ */
static int test_mq_msg_too_large(void)
{
    message_queue_t *mq = mq_create(5, 16);
    TEST_ASSERT(mq != NULL, "mq_create should succeed");

    /* 发送 17 字节数据（超过配置的 16 字节上限） */
    int ret = mq_send(mq, "0123456789abcdefX", 17);
    TEST_ASSERT(ret == -EMSGSIZE, "send larger than msg_size should return -EMSGSIZE");
    TEST_ASSERT(mq_get_count(mq) == 0, "count should still be 0");

    /* 非阻塞发送也一样 */
    ret = mq_try_send(mq, "0123456789abcdefX", 17);
    TEST_ASSERT(ret == -EMSGSIZE, "try_send larger than msg_size should return -EMSGSIZE");

    /* 16 字节正好等于 msg_size，应成功 */
    ret = mq_send(mq, "0123456789abcdef", 16);
    TEST_ASSERT(ret == 0, "send exactly msg_size should succeed");

    mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 M: 空数据块
 * ================================================================ */
static int test_mq_zero_size(void)
{
    message_queue_t *mq = mq_create(5, 16);
    TEST_ASSERT(mq != NULL, "mq_create should succeed");

    TEST_ASSERT(mq_send(mq, NULL, 0) == 0, "zero-size send should succeed");
    TEST_ASSERT(mq_get_count(mq) == 1, "count should be 1");

    char buf[16];
    ssize_t rlen = mq_recv(mq, buf, sizeof(buf));
    TEST_ASSERT(rlen == 0, "zero-size recv should return 0");

    mq_destroy(mq);
    return 0;
}

/* ================================================================
 * 测试 N: 多线程生产-消费
 * ================================================================ */

static message_queue_t *g_pc_mq;
static volatile int g_pc_sent_count;
static volatile int g_pc_recv_count;
static volatile int g_pc_done;
static volatile int g_pc_error;
static int g_pc_expected[1000]; /* 静态存储避免栈溢出 (4000 字节) */

static void producer_entry(void *arg)
{
    int id = (int)(umword_t)arg;
    int base = id * 500;

    for (int i = 0; i < 500; i++)
    {
        int seq = base + i;
        while (mq_try_send(g_pc_mq, &seq, sizeof(seq)) != 0)
        {
            thread_schedule();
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
        ssize_t rlen = mq_recv(g_pc_mq, &seq, sizeof(seq));
        if (rlen == (ssize_t)sizeof(seq))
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
    thread_t *p1, *p2, *c1;
    thread_t *threads[3];

    g_pc_mq = mq_create(50, sizeof(int));
    TEST_ASSERT(g_pc_mq != NULL, "mq_create should succeed");
    g_pc_sent_count = 0;
    g_pc_recv_count = 0;
    g_pc_done = 0;
    g_pc_error = 0;

    p1 = thread_create(2048, 3);
    p2 = thread_create(2048, 3);
    c1 = thread_create(2048, 3);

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
        cpu_sleep();
    }

    TEST_ASSERT(g_pc_error == 0, "no error during producer-consumer test");
    TEST_ASSERT(g_pc_sent_count == 1000, "all 1000 messages should be sent");
    TEST_ASSERT(g_pc_recv_count == 1000, "all 1000 messages should be received");

    mq_destroy(g_pc_mq);
    return 0;
}
static uint8_t g_static_pool[5 * MQ_SLOT_SIZE(16)];

/* ================================================================
 * 测试 O: 静态初始化 (mq_init / mq_deinit)
 * ================================================================ */
static int test_mq_static_init(void)
{
    message_queue_t mq;

    mq_init(&mq, g_static_pool, sizeof(g_static_pool), 5, 16);

    TEST_ASSERT(mq_get_count(&mq) == 0, "initial count should be 0");

    TEST_ASSERT(mq_send(&mq, "hello", 5) == 0, "send on static mq");
    TEST_ASSERT(mq_get_count(&mq) == 1, "count should be 1");

    char buf[16];
    ssize_t rlen = mq_recv(&mq, buf, sizeof(buf));
    TEST_ASSERT(rlen == 5, "recv should return 5");
    TEST_ASSERT(mq_get_count(&mq) == 0, "count should be 0");

    mq_deinit(&mq);
    return 0;
}

/* ================================================================
 * 测试 P: 静态 deinit 唤醒等待者
 * ================================================================ */

static message_queue_t g_static_mq;
static volatile int g_static_recver_result;

static void static_recver_entry(void *arg)
{
    (void)arg;
    char buf[16];
    ssize_t ret = mq_recv(&g_static_mq, buf, sizeof(buf));
    g_static_recver_result = (int)ret;
    g_recv_timeout_done = 1;
}

static int test_mq_static_deinit_wake(void)
{
    thread_t *recver;

    mq_init(&g_static_mq, g_static_pool, sizeof(g_static_pool), 3, 16);

    g_static_recver_result = 999;
    g_recv_timeout_done = 0;

    recver = thread_create_run(2048, 2, static_recver_entry, NULL);
    TEST_ASSERT(recver != NULL, "recver thread creation");

    for (volatile int i = 0; i < 10000; i++)
    {
        __asm__ volatile("nop");
    }

    mq_deinit(&g_static_mq);

    while (!g_recv_timeout_done)
    {
        sti();
        __asm__ volatile("wfi" ::: "memory");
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
    message_queue_t *mq = mq_create(5, 16);
    TEST_ASSERT(mq != NULL, "mq_create should succeed");

    TEST_ASSERT(mq_get_free_slots(mq) == 5, "all 5 slots should be free initially");

    mq_send(mq, "a", 1);
    TEST_ASSERT(mq_get_free_slots(mq) == 4, "4 slots after 1 send");

    mq_send(mq, "b", 1);
    TEST_ASSERT(mq_get_free_slots(mq) == 3, "3 slots after 2 sends");

    char buf[16];
    mq_recv(mq, buf, sizeof(buf));
    TEST_ASSERT(mq_get_free_slots(mq) == 4, "4 slots after 1 recv");

    mq_recv(mq, buf, sizeof(buf));
    TEST_ASSERT(mq_get_free_slots(mq) == 5, "all 5 slots free after all recvs");

    mq_destroy(mq);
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
    {"recv_truncate", test_mq_recv_truncate},
    {"destroy_wake_recver", test_mq_destroy_wake_recver},
    {"destroy_wake_sender", test_mq_destroy_wake_sender},
    {"msg_too_large", test_mq_msg_too_large},
    {"zero_size_msg", test_mq_zero_size},
    {"producer_consumer", test_mq_producer_consumer},
    {"free_slots", test_mq_free_slots},
    {"static_deinit_wake", test_mq_static_deinit_wake},
};

test_suite_t mq_test_suite = {
    .name = "message_queue",
    .tests = mq_tests,
    .count = ARRARY_LEN(mq_tests),
};
