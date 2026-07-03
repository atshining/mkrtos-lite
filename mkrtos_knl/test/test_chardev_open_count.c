/**
 * @file test_chardev_open_count.c
 * @brief 字符设备框架 open/close 配对与 open_count 机制测试
 *
 * 验证 mk_chardev_open / mk_chardev_close 的首次/末次回调语义：
 * - 多次 open 仅首次调用驱动 open 回调
 * - 多次 close 仅末次调用驱动 close 回调
 * - close 未打开的设备返回 -EINVAL
 * - open 失败时回退 open_count
 */

#include <test.h>
#include <chardev.h>
#include <string.h>
#include <err.h>
#include <fcntl.h>
#include <printk.h>

/* ================================================================
 * Mock 设备 — 带 open/close 计数器的驱动
 * ================================================================ */

static int mock_open_count;   /**< 驱动 open 回被调用的次数 */
static int mock_close_count;  /**< 驱动 close 回被调用的次数 */
static int mock_open_fail;    /**< 若非零，open 返回此错误码 */

static int mock_counted_open(void *priv, int flags)
{
    (void)priv;
    (void)flags;

    if (mock_open_fail)
        return mock_open_fail;

    mock_open_count++;
    return 0;
}

static int mock_counted_close(void *priv)
{
    (void)priv;
    mock_close_count++;
    return 0;
}

static int mock_write(void *priv, const uint8_t *buf, size_t len, int flags)
{
    (void)priv; (void)buf; (void)len; (void)flags;
    return (int)len;
}

static int mock_read(void *priv, uint8_t *buf, size_t len, int flags)
{
    (void)priv; (void)buf; (void)len; (void)flags;
    return 0;
}

static int mock_ioctl(void *priv, int cmd, void *arg)
{
    (void)priv; (void)cmd; (void)arg;
    return -ENOSYS;
}

static const mk_chardev_ops_t mock_counted_ops = {
    .open  = mock_counted_open,
    .close = mock_counted_close,
    .write = mock_write,
    .read  = mock_read,
    .ioctl = mock_ioctl,
};

static mk_chardev_t mock_counted_dev;

/** 重置 mock 状态并注册设备 */
static void mock_counted_setup(void)
{
    mock_open_count = 0;
    mock_close_count = 0;
    mock_open_fail = 0;

    mock_counted_dev.name = "mock_counted";
    mock_counted_dev.priv = NULL;
    mock_counted_dev.ops  = &mock_counted_ops;
    mk_chardev_register(&mock_counted_dev);
}

/** 注销 mock 设备 */
static void mock_counted_teardown(void)
{
    mk_chardev_unregister(&mock_counted_dev);
}

/* ================================================================
 * 测试用例
 * ================================================================ */

/**
 * @brief 测试多次 open 仅首次调用驱动 open 回调
 *
 * 场景:
 *   1. 注册 mock 设备
 *   2. mk_chardev_open 3 次
 *   3. 验证 mock_open_count == 1（驱动 open 仅被调用一次）
 *   4. close 3 次恢复
 */
static int test_open_count_multi_open(void)
{
    int ret;

    mock_counted_setup();

    /* 第一次打开 → 应触发驱动 open */
    ret = mk_chardev_open(&mock_counted_dev, 0);
    TEST_ASSERT(ret == 0, "first open should succeed");
    TEST_ASSERT(mock_open_count == 1, "first open should call driver open once");

    /* 第二次打开 → 不应触发驱动 open */
    ret = mk_chardev_open(&mock_counted_dev, 0);
    TEST_ASSERT(ret == 0, "second open should succeed");
    TEST_ASSERT(mock_open_count == 1, "second open should NOT call driver open");

    /* 第三次打开 → 不应触发驱动 open */
    ret = mk_chardev_open(&mock_counted_dev, 0);
    TEST_ASSERT(ret == 0, "third open should succeed");
    TEST_ASSERT(mock_open_count == 1, "third open should NOT call driver open");

    /* 逐次关闭恢复状态 */
    mk_chardev_close(&mock_counted_dev);
    mk_chardev_close(&mock_counted_dev);
    mk_chardev_close(&mock_counted_dev);

    mock_counted_teardown();
    return 0;
}

/**
 * @brief 测试仅末次 close 调用驱动 close 回调
 *
 * 场景:
 *   1. 打开 3 次
 *   2. close 前两次 → 不应触发驱动 close
 *   3. close 第三次 → 应触发驱动 close（仅一次）
 */
static int test_open_count_multi_close(void)
{
    int ret;

    mock_counted_setup();

    /* 打开 3 次 */
    mk_chardev_open(&mock_counted_dev, 0);
    mk_chardev_open(&mock_counted_dev, 0);
    mk_chardev_open(&mock_counted_dev, 0);

    /* 第一次关闭 → 不应触发驱动 close */
    ret = mk_chardev_close(&mock_counted_dev);
    TEST_ASSERT(ret == 0, "first close should succeed");
    TEST_ASSERT(mock_close_count == 0, "first close should NOT call driver close");

    /* 第二次关闭 → 不应触发驱动 close */
    ret = mk_chardev_close(&mock_counted_dev);
    TEST_ASSERT(ret == 0, "second close should succeed");
    TEST_ASSERT(mock_close_count == 0, "second close should NOT call driver close");

    /* 第三次关闭 → 应触发驱动 close */
    ret = mk_chardev_close(&mock_counted_dev);
    TEST_ASSERT(ret == 0, "third close should succeed");
    TEST_ASSERT(mock_close_count == 1, "third close SHOULD call driver close once");

    mock_counted_teardown();
    return 0;
}

/**
 * @brief 测试 close 未打开的设备返回 -EINVAL
 *
 * 通过 mk_chardev_close 直接关闭已注册但从未 open 过的设备，
 * 验证返回 -EINVAL。
 */
static int test_close_without_open(void)
{
    int ret;

    mock_counted_setup();

    /* 未 open 就 close → 应返回 -EINVAL */
    ret = mk_chardev_close(&mock_counted_dev);
    TEST_ASSERT(ret == -EINVAL, "close without open should return -EINVAL");
    TEST_ASSERT(mock_close_count == 0, "close without open should NOT call driver close");

    mock_counted_teardown();
    return 0;
}

/**
 * @brief 测试 open 失败时回退 open_count
 *
 * 场景:
 *   1. 设置 mock_open_fail = -ENODEV
 *   2. 首次 open 失败 → open_count 应回退为 0
 *   3. 清除 mock_open_fail, 重新 open → 应成功触发驱动 open
 *   4. close → 应触发驱动 close（因为只有一次成功 open）
 */
static int test_open_fail_rollback(void)
{
    int ret;

    mock_counted_setup();

    /* 设置 open 失败 */
    mock_open_fail = -ENODEV;

    /* 首次 open → 应失败 */
    ret = mk_chardev_open(&mock_counted_dev, 0);
    TEST_ASSERT(ret == -ENODEV, "open should fail with -ENODEV");
    TEST_ASSERT(mock_open_count == 0, "failed open should NOT increment driver counter");

    /* close 未打开的设备 → 应返回 -EINVAL（因为 open_count 已回退） */
    ret = mk_chardev_close(&mock_counted_dev);
    TEST_ASSERT(ret == -EINVAL, "close after failed open should return -EINVAL");

    /* 清除错误，重新 open → 应成功 */
    mock_open_fail = 0;

    ret = mk_chardev_open(&mock_counted_dev, 0);
    TEST_ASSERT(ret == 0, "reopen after failed open should succeed");
    TEST_ASSERT(mock_open_count == 1, "reopen should call driver open");

    /* 关闭 → 应触发驱动 close */
    ret = mk_chardev_close(&mock_counted_dev);
    TEST_ASSERT(ret == 0, "close after successful reopen should succeed");
    TEST_ASSERT(mock_close_count == 1, "close should call driver close once");

    mock_counted_teardown();
    return 0;
}

/**
 * @brief 测试 open/close 配对后的 flags 管理
 *
 * 验证:
 *   1. 首次 open 设置 flags
 *   2. 非首次 open 不覆盖 flags（防止覆盖首位打开者的标志）
 *   3. 非末次 close 不清零
 *   4. 末次 close 清零
 */
static int test_open_count_flags_lifecycle(void)
{
    mock_counted_setup();

    /* 首次 open 设置 flags */
    mk_chardev_open(&mock_counted_dev, O_NONBLOCK);
    TEST_ASSERT(mock_counted_dev.flags == O_NONBLOCK,
                "flags should be O_NONBLOCK after first open");

    /* 非首次 open 不覆盖 flags */
    mk_chardev_open(&mock_counted_dev, O_RDWR);
    TEST_ASSERT(mock_counted_dev.flags == O_NONBLOCK,
                "flags should NOT be overwritten by second open");

    /* 第一次 close → flags 不变 */
    mk_chardev_close(&mock_counted_dev);
    TEST_ASSERT(mock_counted_dev.flags != 0,
                "flags should NOT be cleared on non-last close");

    /* 末次 close → flags 清零 */
    mk_chardev_close(&mock_counted_dev);
    TEST_ASSERT(mock_counted_dev.flags == 0,
                "flags should be cleared on last close");

    mock_counted_teardown();
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t chardev_open_count_tests[] = {
    {"chardev_open_count_multi_open",  test_open_count_multi_open},
    {"chardev_open_count_multi_close", test_open_count_multi_close},
    {"chardev_close_without_open",     test_close_without_open},
    {"chardev_open_fail_rollback",     test_open_fail_rollback},
    {"chardev_open_count_flags",       test_open_count_flags_lifecycle},
};

test_suite_t chardev_open_count_test_suite = {
    .name  = "chardev_open_count",
    .tests = chardev_open_count_tests,
    .count = ARRARY_LEN(chardev_open_count_tests),
};
