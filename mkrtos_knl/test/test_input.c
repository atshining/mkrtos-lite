/**
 * @file test_input.c
 * @author ATShining (1358745329@qq.com)
 * @brief Input 子系统测试套件 — 设备注册、事件缓冲、阻塞/非阻塞 IO、并发
 * @version 0.2
 * @date 2026-06-24
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <test.h>
#include <input_core.h>
#include <chardev.h>
#include <string.h>
#include <err.h>
#include <fcntl.h>
#include <poll.h>

/* ================================================================
 * 测试用静态数据
 * ================================================================ */

#define TEST_BUF_SIZE  16

static input_event_t test_ev_buf[TEST_BUF_SIZE];

static input_dev_t test_input_dev = {
    .name     = "test_input",
    .info = {
        .name        = "Test Input Device",
        .ev_bitmask  = (1U << EV_SYN) | (1U << EV_KEY) | (1U << EV_ABS) | (1U << EV_REL),
        .abs_max     = { 100, 100, 100, 100 },
        .abs_min     = { 0, 0, 0, 0 },
    },
    .ev_buf   = test_ev_buf,
    .buf_size = TEST_BUF_SIZE,
};

/* 辅助: 清空环形缓冲区 */
static void drain_buffer(input_dev_t *dev)
{
    input_event_t ev;
    while (chardev_read(&dev->dev, (uint8_t *)&ev,
                        sizeof(ev), O_NONBLOCK) > 0)
    { }
}

/* ================================================================
 * 测试 1: 设备注册
 * ================================================================ */

static int test_input_register(void)
{
    int ret;

    ret = input_dev_register(&test_input_dev);
    TEST_ASSERT(ret == 0, "register valid device should succeed");

    ret = input_dev_register(&test_input_dev);
    TEST_ASSERT(ret == -EEXIST, "register duplicate name should return -EEXIST");

    return 0;
}

/* ================================================================
 * 测试 2: 设备查找
 * ================================================================ */

static int test_input_find(void)
{
    input_dev_t *found;

    found = input_dev_find("test_input");
    TEST_ASSERT(found == &test_input_dev, "find by name should return device");

    found = input_dev_find("nonexistent");
    TEST_ASSERT(found == NULL, "find nonexistent should return NULL");

    found = input_dev_find(NULL);
    TEST_ASSERT(found == NULL, "find NULL name should return NULL");

    return 0;
}

/* ================================================================
 * 测试 3: 事件上报与非阻塞读取
 * ================================================================ */

static int test_input_report_and_read_nonblock(void)
{
    input_event_t ev;
    int ret;

    drain_buffer(&test_input_dev);

    ret = input_report_event(&test_input_dev, EV_KEY, BTN_TOUCH, 1);
    TEST_ASSERT(ret == 0, "report EV_KEY should succeed");
    ret = input_report_event(&test_input_dev, EV_ABS, ABS_X, 50);
    TEST_ASSERT(ret == 0, "report EV_ABS X should succeed");
    ret = input_report_event(&test_input_dev, EV_ABS, ABS_Y, 30);
    TEST_ASSERT(ret == 0, "report EV_ABS Y should succeed");
    ret = input_report_syn(&test_input_dev);
    TEST_ASSERT(ret == 0, "report EV_SYN should succeed");

    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ret == (int)sizeof(input_event_t), "nonblock read 1");
    TEST_ASSERT(ev.type == EV_KEY && ev.code == BTN_TOUCH && ev.value == 1,
                "event 1: EV_KEY/BTN_TOUCH/1");

    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ret == (int)sizeof(input_event_t), "nonblock read 2");
    TEST_ASSERT(ev.type == EV_ABS && ev.code == ABS_X && ev.value == 50,
                "event 2: EV_ABS/ABS_X/50");

    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ret == (int)sizeof(input_event_t), "nonblock read 3");
    TEST_ASSERT(ev.type == EV_ABS && ev.code == ABS_Y && ev.value == 30,
                "event 3: EV_ABS/ABS_Y/30");

    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ret == (int)sizeof(input_event_t), "nonblock read 4");
    TEST_ASSERT(ev.type == EV_SYN, "event 4: EV_SYN");

    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ret == -EAGAIN, "empty buffer should return -EAGAIN");

    return 0;
}

/* ================================================================
 * 测试 4: write 注入事件
 * ================================================================ */

static int test_input_write_inject(void)
{
    input_event_t ev_in, ev_out;
    int ret;

    drain_buffer(&test_input_dev);

    ev_in.type  = EV_ABS;
    ev_in.code  = ABS_MT_POSITION_X;
    ev_in.value = 64;

    ret = chardev_write(&test_input_dev.dev, (const uint8_t *)&ev_in,
                        sizeof(ev_in), 0);
    TEST_ASSERT(ret == (int)sizeof(input_event_t),
                "write event should return event size");

    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev_out,
                       sizeof(ev_out), O_NONBLOCK);
    TEST_ASSERT(ret == (int)sizeof(input_event_t), "read injected event");
    TEST_ASSERT(ev_out.type  == EV_ABS, "type match");
    TEST_ASSERT(ev_out.code  == ABS_MT_POSITION_X, "code match");
    TEST_ASSERT(ev_out.value == 64, "value match");

    return 0;
}

/* ================================================================
 * 测试 5: write 注入 — 错误参数
 * ================================================================ */

static int test_input_write_invalid(void)
{
    input_event_t ev;
    int ret;

    /* NULL 缓冲区 */
    ret = chardev_write(&test_input_dev.dev, NULL, sizeof(ev), 0);
    TEST_ASSERT(ret == -EINVAL, "write NULL buf should return -EINVAL");

    /* 太小的缓冲区 */
    {
        uint8_t tiny[4] = {0};
        ret = chardev_write(&test_input_dev.dev, tiny, 4, 0);
        TEST_ASSERT(ret == -EINVAL, "write small buf should return -EINVAL");
    }

    /* write multiple events back-to-back */
    drain_buffer(&test_input_dev);
    for (int i = 0; i < 5; i++)
    {
        ev.type  = EV_REL;
        ev.code  = (uint16_t)i;
        ev.value = i * 10;
        ret = chardev_write(&test_input_dev.dev, (const uint8_t *)&ev,
                            sizeof(ev), 0);
        TEST_ASSERT(ret == (int)sizeof(input_event_t), "write batch should succeed");
    }

    /* 验证全部可读取 */
    for (int i = 0; i < 5; i++)
    {
        ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                           sizeof(ev), O_NONBLOCK);
        TEST_ASSERT(ret == (int)sizeof(input_event_t), "read batch back");
        TEST_ASSERT(ev.type == EV_REL && ev.value == i * 10,
                    "batch event value match");
    }

    return 0;
}

/* ================================================================
 * 测试 6: poll 支持
 * ================================================================ */

static int test_input_poll(void)
{
    int revents;

    drain_buffer(&test_input_dev);

    revents = chardev_poll(&test_input_dev.dev, POLLIN);
    TEST_ASSERT(!(revents & POLLIN), "poll empty → no POLLIN");

    input_report_event(&test_input_dev, EV_KEY, BTN_TOUCH, 1);
    revents = chardev_poll(&test_input_dev.dev, POLLIN);
    TEST_ASSERT((revents & POLLIN) != 0, "poll after event → POLLIN");

    /* 消费后再次 poll */
    {
        input_event_t ev;
        chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                     sizeof(ev), O_NONBLOCK);
    }
    revents = chardev_poll(&test_input_dev.dev, POLLIN);
    TEST_ASSERT(!(revents & POLLIN), "poll after drain → no POLLIN");

    return 0;
}

/* ================================================================
 * 测试 7: poll — 请求 POLLOUT 不应答（只读设备）
 * ================================================================ */

static int test_input_poll_write(void)
{
    int revents;

    revents = chardev_poll(&test_input_dev.dev, POLLOUT);
    TEST_ASSERT(!(revents & POLLOUT), "POLLOUT should not be returned");

    revents = chardev_poll(&test_input_dev.dev, POLLIN | POLLOUT);
    TEST_ASSERT(!(revents & POLLOUT), "POLLIN|POLLOUT → no POLLOUT");
    /* POLLIN 可能为 0 (缓冲区空), 这是正确的 */

    return 0;
}

/* ================================================================
 * 测试 8: ioctl — 获取设备信息
 * ================================================================ */

static int test_input_ioctl_get_info(void)
{
    input_info_t info;
    int ret;

    ret = chardev_ioctl(&test_input_dev.dev, INPUT_IOC_GET_INFO, &info);
    TEST_ASSERT(ret == 0, "GET_INFO should succeed");
    TEST_ASSERT(strcmp(info.name, "Test Input Device") == 0, "name match");
    TEST_ASSERT(info.abs_max[0] == 100, "abs_max X == 100");
    TEST_ASSERT(info.abs_min[1] == 0,   "abs_min Y == 0");

    ret = chardev_ioctl(&test_input_dev.dev, INPUT_IOC_GET_INFO, NULL);
    TEST_ASSERT(ret == -EINVAL, "GET_INFO NULL → -EINVAL");

    return 0;
}

/* ================================================================
 * 测试 9: ioctl — 设置 ABS 轴范围
 * ================================================================ */

static int test_input_ioctl_set_abs_range(void)
{
    uint16_t range[4] = { 0, 128, 0, 64 };
    input_info_t info;
    int ret;

    ret = chardev_ioctl(&test_input_dev.dev, INPUT_IOC_SET_ABS_RANGE, range);
    TEST_ASSERT(ret == 0, "SET_ABS_RANGE should succeed");

    ret = chardev_ioctl(&test_input_dev.dev, INPUT_IOC_GET_INFO, &info);
    TEST_ASSERT(ret == 0, "GET_INFO after SET_ABS_RANGE");
    TEST_ASSERT(info.abs_max[0] == 128, "abs_max X updated");
    TEST_ASSERT(info.abs_max[1] == 64,  "abs_max Y updated");

    /* invalid: max <= min */
    range[1] = 0;
    ret = chardev_ioctl(&test_input_dev.dev, INPUT_IOC_SET_ABS_RANGE, range);
    TEST_ASSERT(ret == -EINVAL, "max<=min → -EINVAL");

    return 0;
}

/* ================================================================
 * 测试 10: ioctl — 未知命令
 * ================================================================ */

static int test_input_ioctl_unknown(void)
{
    int ret;

    ret = chardev_ioctl(&test_input_dev.dev, 0xFF, NULL);
    TEST_ASSERT(ret == -ENOSYS, "unknown ioctl → -ENOSYS");

    return 0;
}

/* ================================================================
 * 测试 11: 环形缓冲区满覆盖
 * ================================================================ */

static int test_input_ringbuf_overflow(void)
{
    input_event_t ev;
    int i, ret;

    drain_buffer(&test_input_dev);

    /* 填满 */
    for (i = 0; i < TEST_BUF_SIZE; i++)
    {
        ret = input_report_event(&test_input_dev, EV_ABS, (uint16_t)i, i);
        TEST_ASSERT(ret == 0, "fill should succeed");
    }

    /* 溢出覆盖最旧的 */
    ret = input_report_event(&test_input_dev, EV_KEY, BTN_TOUCH, 1);
    TEST_ASSERT(ret == 0, "overflow should succeed");

    /* 读取全部 */
    for (i = 0; i < TEST_BUF_SIZE; i++)
    {
        ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                           sizeof(ev), O_NONBLOCK);
        TEST_ASSERT(ret == (int)sizeof(input_event_t), "drain after overflow");
    }

    /* 最后一个应是最新的溢出事件 (BTN_TOUCH) */
    TEST_ASSERT(ev.type == EV_KEY && ev.code == BTN_TOUCH,
                "last event should be overflow event");

    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ret == -EAGAIN, "should be empty after drain");

    return 0;
}

/* ================================================================
 * 测试 12: 环形缓冲区 — 多次溢出-排空循环
 * ================================================================ */

static int test_input_ringbuf_overflow_cycle(void)
{
    input_event_t ev;
    int ret;

    drain_buffer(&test_input_dev);

    /* 三轮 "填满→溢出→排空" */
    for (int cycle = 0; cycle < 3; cycle++)
    {
        for (int i = 0; i < TEST_BUF_SIZE; i++)
        {
            ret = input_report_event(&test_input_dev, EV_ABS,
                                     (uint16_t)(cycle * 100 + i), cycle);
            TEST_ASSERT(ret == 0, "cycle fill");
        }

        /* 溢出 2 个事件 */
        input_report_event(&test_input_dev, EV_SYN, 0, 0);
        input_report_syn(&test_input_dev);

        /* 排空 */
        int count = 0;
        while (chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                            sizeof(ev), O_NONBLOCK) > 0)
        {
            count++;
        }
        TEST_ASSERT(count == TEST_BUF_SIZE,
                    "drain count should equal buf_size after overflow");
    }

    return 0;
}

/* ================================================================
 * 测试 13: 无效参数
 * ================================================================ */

static int test_input_invalid_params(void)
{
    int ret;

    ret = input_dev_register(NULL);
    TEST_ASSERT(ret == -EINVAL, "register NULL → -EINVAL");

    {
        input_dev_t bad_dev = test_input_dev;
        bad_dev.name = NULL;
        ret = input_dev_register(&bad_dev);
        TEST_ASSERT(ret == -EINVAL, "register NULL name → -EINVAL");
    }

    ret = input_report_event(NULL, EV_KEY, 0, 0);
    TEST_ASSERT(ret == -EINVAL, "report to NULL → -EINVAL");

    {
        uint8_t tiny[4];
        ret = chardev_read(&test_input_dev.dev, tiny, 4, O_NONBLOCK);
        TEST_ASSERT(ret == -EINVAL, "read small buf → -EINVAL");
    }

    /* read NULL buffer */
    ret = chardev_read(&test_input_dev.dev, NULL, sizeof(input_event_t),
                       O_NONBLOCK);
    TEST_ASSERT(ret == -EINVAL, "read NULL buf → -EINVAL");

    /* ioctl SET_ABS_RANGE NULL */
    ret = chardev_ioctl(&test_input_dev.dev, INPUT_IOC_SET_ABS_RANGE, NULL);
    TEST_ASSERT(ret == -EINVAL, "SET_ABS_RANGE NULL → -EINVAL");

    return 0;
}

/* ================================================================
 * 测试 14: MT 协议事件 (按下/移动/抬起)
 * ================================================================ */

static int test_input_mt_protocol(void)
{
    input_event_t ev;
    int ret;

    drain_buffer(&test_input_dev);

    /* 按下 */
    input_report_event(&test_input_dev, EV_ABS, ABS_MT_TRACKING_ID, 0);
    input_report_event(&test_input_dev, EV_ABS, ABS_MT_POSITION_X, 60);
    input_report_event(&test_input_dev, EV_ABS, ABS_MT_POSITION_Y, 40);
    input_report_event(&test_input_dev, EV_KEY, BTN_TOUCH, 1);
    input_report_syn(&test_input_dev);

    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_ABS && ev.code == ABS_MT_TRACKING_ID && ev.value == 0,
                "MT down: TRACKING_ID=0");
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_ABS && ev.code == ABS_MT_POSITION_X && ev.value == 60,
                "MT down: X=60");
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_ABS && ev.code == ABS_MT_POSITION_Y && ev.value == 40,
                "MT down: Y=40");
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_KEY && ev.code == BTN_TOUCH && ev.value == 1,
                "MT down: BTN_TOUCH=1");
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_SYN, "MT down: EV_SYN");

    /* 移动 */
    input_report_event(&test_input_dev, EV_ABS, ABS_MT_POSITION_X, 80);
    input_report_event(&test_input_dev, EV_ABS, ABS_MT_POSITION_Y, 50);
    input_report_syn(&test_input_dev);
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_ABS && ev.code == ABS_MT_POSITION_X && ev.value == 80,
                "MT move: X=80");
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_ABS && ev.code == ABS_MT_POSITION_Y && ev.value == 50,
                "MT move: Y=50");
    /* 消费移动帧的 EV_SYN */
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_SYN, "MT move: EV_SYN");

    /* 抬起 */
    input_report_event(&test_input_dev, EV_ABS, ABS_MT_TRACKING_ID, -1);
    input_report_event(&test_input_dev, EV_KEY, BTN_TOUCH, 0);
    input_report_syn(&test_input_dev);
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_ABS && ev.code == ABS_MT_TRACKING_ID && ev.value == -1,
                "MT lift: TRACKING_ID=-1");
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_KEY && ev.code == BTN_TOUCH && ev.value == 0,
                "MT lift: BTN_TOUCH=0");
    /* 消费抬起帧的 EV_SYN */
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_SYN, "MT lift: EV_SYN");

    return 0;
}

/* ================================================================
 * 测试 15: EV_REL 相对坐标事件
 * ================================================================ */

static int test_input_rel_events(void)
{
    input_event_t ev;
    int ret;

    drain_buffer(&test_input_dev);

    input_report_event(&test_input_dev, EV_REL, 0x00, 5);   /* REL_X */
    input_report_event(&test_input_dev, EV_REL, 0x01, -3);  /* REL_Y */
    input_report_syn(&test_input_dev);

    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_REL && ev.code == 0x00 && ev.value == 5,
                "EV_REL X=5");
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ev.type == EV_REL && ev.code == 0x01 && ev.value == -3,
                "EV_REL Y=-3");

    return 0;
}

/* ================================================================
 * 测试 16: 阻塞读取 — 多线程 sem_wait/sem_post
 * ================================================================ */

/* 生产者线程参数 */
typedef struct {
    input_dev_t *dev;
    int delay_ticks;
} block_test_arg_t;

static void block_read_producer(void *arg)
{
    block_test_arg_t *a = (block_test_arg_t *)arg;

    schedule_timeout(a->delay_ticks);

    input_report_event(a->dev, EV_KEY, BTN_TOUCH, 1);
    input_report_syn(a->dev);
}

static int test_input_blocking_read(void)
{
    input_event_t ev;
    int ret;

    drain_buffer(&test_input_dev);

    /* 启用阻塞模式 */
    input_dev_enable_blocking(&test_input_dev);

    /* 创建生产者线程 (优先级 2, 同测试线程) */
    block_test_arg_t arg = { .dev = &test_input_dev, .delay_ticks = 3 };
    thread_t *producer = thread_create_run(1024, 2,
                                            block_read_producer, &arg);
    TEST_ASSERT(producer != NULL, "create producer thread");

    /*
     * 阻塞读取 (flags=0)。测试线程阻塞在 sem_wait，
     * 3 ticks 后生产者上报事件 → sem_post → 唤醒。
     */
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), 0); /* 阻塞 */
    TEST_ASSERT(ret == (int)sizeof(input_event_t),
                "blocking read should return event");
    TEST_ASSERT(ev.type == EV_KEY && ev.code == BTN_TOUCH && ev.value == 1,
                "blocking read: BTN_TOUCH=1");

    /* EV_SYN */
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), 0);
    TEST_ASSERT(ret == (int)sizeof(input_event_t),
                "blocking read: EV_SYN");
    TEST_ASSERT(ev.type == EV_SYN, "blocking read: type=EV_SYN");

    return 0;
}

/* ================================================================
 * 测试 17: 阻塞读取 — 超时场景 (非阻塞立即返回)
 * ================================================================ */

static int test_input_blocking_read_nonblock_fallback(void)
{
    input_event_t ev;
    int ret;

    drain_buffer(&test_input_dev);

    /* O_NONBLOCK: 即使 blocking_ready, 也应立即返回 -EAGAIN */
    ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                       sizeof(ev), O_NONBLOCK);
    TEST_ASSERT(ret == -EAGAIN, "O_NONBLOCK on empty buffer → -EAGAIN");

    return 0;
}

/* ================================================================
 * 测试 18: 大批量事件吞吐
 * ================================================================ */

#define STRESS_COUNT  200

static int test_input_stress_throughput(void)
{
    input_event_t ev;
    int ret, i;

    drain_buffer(&test_input_dev);

    /* 连续写入大量事件 (溢出是预期行为) */
    for (i = 0; i < STRESS_COUNT; i++)
    {
        ret = input_report_event(&test_input_dev, EV_ABS,
                                 (uint16_t)(i % 256), i);
        TEST_ASSERT(ret == 0, "stress: report");
    }
    input_report_syn(&test_input_dev);

    /* 排空 */
    int read_count = 0;
    while (chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                        sizeof(ev), O_NONBLOCK) > 0)
    {
        read_count++;
    }
    TEST_ASSERT(read_count > 0, "stress: some events should be readable");
    TEST_ASSERT(read_count <= TEST_BUF_SIZE,
                "stress: read count bounded by buf_size");

    return 0;
}

/* ================================================================
 * 测试 19: 环形缓冲区精确边界 — 一进一出交替
 * ================================================================ */

static int test_input_ringbuf_one_by_one(void)
{
    input_event_t ev;
    int ret;

    drain_buffer(&test_input_dev);

    /* 写入一个 → 读取一个, 反复多次, 测试 head/tail 精确追踪 */
    for (int i = 0; i < 50; i++)
    {
        ev.type  = EV_KEY;
        ev.code  = BTN_TOUCH;
        ev.value = i % 2; /* 交替 0/1 */

        /* 通过 write 注入确保可追踪 */
        ret = chardev_write(&test_input_dev.dev, (const uint8_t *)&ev,
                            sizeof(ev), 0);
        TEST_ASSERT(ret == (int)sizeof(input_event_t),
                    "one-by-one: write");

        ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                           sizeof(ev), O_NONBLOCK);
        TEST_ASSERT(ret == (int)sizeof(input_event_t),
                    "one-by-one: read");
        TEST_ASSERT(ev.value == i % 2, "one-by-one: value match");
    }

    return 0;
}

/* ================================================================
 * 测试 20: 多次 sem_post 累积 — sem_wait 应逐个消费
 * ================================================================ */

static void multi_post_producer(void *arg)
{
    input_dev_t *dev = (input_dev_t *)arg;

    schedule_timeout(2);

    input_report_event(dev, EV_ABS, ABS_X, 10);
    input_report_event(dev, EV_ABS, ABS_Y, 20);
    input_report_event(dev, EV_KEY, BTN_TOUCH, 1);
    input_report_syn(dev);
}

static int test_input_blocking_read_multi(void)
{
    input_event_t ev;
    int ret;

    drain_buffer(&test_input_dev);

    thread_t *producer = thread_create_run(1024, 2,
                                            multi_post_producer,
                                            &test_input_dev);
    TEST_ASSERT(producer != NULL, "create multi-post producer");

    /* 逐次阻塞读取, 应能读到所有 4 个事件 */
    for (int i = 0; i < 4; i++)
    {
        ret = chardev_read(&test_input_dev.dev, (uint8_t *)&ev,
                           sizeof(ev), 0); /* 阻塞 */
        TEST_ASSERT(ret == (int)sizeof(input_event_t),
                    "multi-post: read should succeed");
    }

    return 0;
}

/* ================================================================
 * 测试套件定义
 * ================================================================ */

static test_case_t input_test_cases[] = {
    /* 基础 API */
    { "register",                     test_input_register },
    { "find",                         test_input_find },
    { "report_and_read_nonblock",     test_input_report_and_read_nonblock },
    { "write_inject",                 test_input_write_inject },
    { "write_invalid_params",         test_input_write_invalid },

    /* poll */
    { "poll",                         test_input_poll },
    { "poll_no_write",                test_input_poll_write },

    /* ioctl */
    { "ioctl_get_info",               test_input_ioctl_get_info },
    { "ioctl_set_abs_range",          test_input_ioctl_set_abs_range },
    { "ioctl_unknown",                test_input_ioctl_unknown },

    /* 环形缓冲区 */
    { "ringbuf_overflow",             test_input_ringbuf_overflow },
    { "ringbuf_overflow_cycle",       test_input_ringbuf_overflow_cycle },
    { "ringbuf_one_by_one",           test_input_ringbuf_one_by_one },

    /* 错误处理 */
    { "invalid_params",               test_input_invalid_params },

    /* 事件协议 */
    { "mt_protocol",                  test_input_mt_protocol },
    { "rel_events",                   test_input_rel_events },

    /* 阻塞读取 (多线程) */
    { "blocking_read",                test_input_blocking_read },
    { "blocking_read_nonblock_fb",    test_input_blocking_read_nonblock_fallback },
    { "blocking_read_multi_post",     test_input_blocking_read_multi },

    /* 压力 */
    { "stress_throughput",            test_input_stress_throughput },
};

test_suite_t input_test_suite = {
    .name  = "Input Subsystem",
    .tests = input_test_cases,
    .count = (int)ARRARY_LEN(input_test_cases),
};
