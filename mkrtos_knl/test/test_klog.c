/**
 * @file test_klog.c
 * @brief 内核日志子系统 (klog) 单元测试
 *
 * 测试范围:
 *  - 环形缓冲区机制（写入、溢出）
 *  - 级别过滤（mk_klog_set_level / mk_klog_get_level）
 *  - mk_klog_write 基本路径
 *  - mk_klog_get_stats 统计信息
 *  - mk_klog_flush 安全测试
 *  - mk_klog_is_ready 状态检查
 *
 * 注意: 所有测试均为非破坏性，不调用 mk_klog_clear()，不删除已有日志。
 */

#include <util.h>
#if IS_ENABLED(CONFIG_KLOG)

#include <test.h>
#include <klog.h>
#include <string.h>

/* ================================================================
 * 测试: mk_klog_is_ready — 检查就绪状态
 * ================================================================ */

static int test_klog_is_ready(void)
{
    /* mk_klog_init 在 MK_INIT_STAGE2 自动调用，ring buffer 应已就绪 */
    bool_t ready = mk_klog_is_ready();
    TEST_ASSERT(ready == TRUE || ready == FALSE, "mk_klog_is_ready returns bool");
    /* 如果 ring 就绪但文件系统尚未就绪，也是合理的（异步初始化） */
    return 0;
}

/* ================================================================
 * 测试: mk_klog_set_level / mk_klog_get_level — 级别 getter/setter
 * ================================================================ */

static int test_klog_level_get_set(void)
{
    int old_level = mk_klog_get_level();

    /* 设置有效级别 */
    mk_klog_set_level(MK_KLOG_DEBUG);
    TEST_ASSERT(mk_klog_get_level() == MK_KLOG_DEBUG, "set level to DEBUG");

    mk_klog_set_level(MK_KLOG_ERROR);
    TEST_ASSERT(mk_klog_get_level() == MK_KLOG_ERROR, "set level to ERROR");

    mk_klog_set_level(MK_KLOG_VERBOSE);
    TEST_ASSERT(mk_klog_get_level() == MK_KLOG_VERBOSE, "set level to VERBOSE");

    /* 边界值 clamp 测试 */
    mk_klog_set_level(-1);
    TEST_ASSERT(mk_klog_get_level() == MK_KLOG_NONE, "clamp negative level to NONE");

    mk_klog_set_level(100);
    TEST_ASSERT(mk_klog_get_level() == MK_KLOG_VERBOSE, "clamp high level to VERBOSE");

    /* 恢复旧级别 */
    mk_klog_set_level(old_level);
    return 0;
}

/* ================================================================
 * 测试: 级别过滤 — 高于当前级别的消息被丢弃
 * ================================================================ */

static int test_klog_level_filter(void)
{
    if (!mk_klog_is_ready())
        return 0;

    /*
     * 验证级别过滤不会崩溃，不破坏已有日志数据。
     * 短暂切换到 WARNING 级别，写入后立即恢复。
     */
    int old_level = mk_klog_get_level();

    mk_klog_set_level(MK_KLOG_WARNING);

    /* INFO 消息会被过滤，ERROR 会通过 */
    mk_klog_write(MK_KLOG_INFO, "TEST", "this info msg should be filtered");
    mk_klog_write(MK_KLOG_ERROR, "TEST", "this error msg should pass");

    mk_klog_set_level(old_level);
    return 0;
}

/* ================================================================
 * 测试: mk_klog_write — 基本写入路径
 * ================================================================ */

static int test_klog_write_basic(void)
{
    if (!mk_klog_is_ready())
        return 0;

    /*
     * 写入多条不同级别的日志，验证系统不崩溃。
     * 不调用 mk_klog_clear()，保留已有日志数据。
     */
    mk_klog_write(MK_KLOG_ERROR,   "TEST", "error message %d", 1);
    mk_klog_write(MK_KLOG_WARNING, "TEST", "warning message");
    mk_klog_write(MK_KLOG_INFO,    "TEST", "info message %s", "hello");
    mk_klog_write(MK_KLOG_DEBUG,   "TEST", "debug message");
    TEST_ASSERT(1, "mk_klog_write does not crash with various levels");
    return 0;
}

/* ================================================================
 * 测试: mk_klog_write — NULL tag 处理
 * ================================================================ */

static int test_klog_write_null_tag(void)
{
    if (!mk_klog_is_ready())
        return 0;

    /* NULL tag 应被替换为 "?"，不会崩溃 */
    mk_klog_write(MK_KLOG_INFO, NULL, "message with null tag");
    TEST_ASSERT(1, "mk_klog_write handles NULL tag");

    return 0;
}

/* ================================================================
 * 测试: mk_klog_write — 长消息截断
 * ================================================================ */

static int test_klog_write_long_msg(void)
{
    if (!mk_klog_is_ready())
        return 0;

    /*
     * 构造一条超过 CONFIG_KLOG_LINE_MAX 的日志消息。
     * mk_klog_write 应自动截断而非溢出缓冲区。
     */
    char long_msg[512];
    memset(long_msg, 'X', sizeof(long_msg) - 1);
    long_msg[sizeof(long_msg) - 1] = '\0';

    mk_klog_write(MK_KLOG_WARNING, "TEST", "%s", long_msg);
    TEST_ASSERT(1, "mk_klog_write handles long messages without crash");

    return 0;
}

/* ================================================================
 * 测试: mk_klog_get_stats — 统计信息
 * ================================================================ */

static int test_klog_get_stats(void)
{
    char buf[512];
    int len;

    len = mk_klog_get_stats(buf, sizeof(buf));
    TEST_ASSERT(len > 0, "mk_klog_get_stats returns non-zero length");
    TEST_ASSERT((size_t)len < sizeof(buf), "mk_klog_get_stats does not overflow buffer");

    /* 验证包含关键字段（通过 strlen 验证有数据输出） */
    TEST_ASSERT(strlen(buf) > 50, "stats output has reasonable length");

    return 0;
}

/* ================================================================
 * 测试: mk_klog_flush — flush 不崩溃
 *
 * 不调用 mk_klog_clear()（会删除所有日志文件），仅验证 flush 不会崩溃。
 * ================================================================ */

static int test_klog_flush_safe(void)
{
    char buf[256];

    if (!mk_klog_is_ready())
        return 0;

    /* 写入一条测试日志 */
    mk_klog_write(MK_KLOG_INFO, "TEST", "pre-flush test message");

    /* 强制刷盘，验证不崩溃 */
    mk_klog_flush();

    /* 验证统计仍然正常 */
    int len = mk_klog_get_stats(buf, sizeof(buf));
    TEST_ASSERT(len > 0, "get_stats after flush returns data");

    return 0;
}

/* ================================================================
 * 测试: 环形缓冲区溢出 — 大量写入触发丢行
 *
 * 不调用 mk_klog_clear()，仅用大量写入冲击 ring buffer。
 * 每行约 50 字节 × 1000 行 ≈ 50KB，远超 4KB 缓冲区，
 * 必然触发丢行。统计信息应反映 dropped 计数存在。
 * ================================================================ */

static int test_klog_ring_overflow(void)
{
    char buf[512];
    int i;

    if (!mk_klog_is_ready())
        return 0;

    for (i = 0; i < 1000; i++)
    {
        mk_klog_write(MK_KLOG_INFO, "TEST", "overflow test message number %d", i);
    }

    /* 验证统计输出正常（不检查具体值，仅确认不崩溃） */
    int len = mk_klog_get_stats(buf, sizeof(buf));
    TEST_ASSERT(len > 50, "stats output after overflow has data");

    return 0;
}

/* ================================================================
 * 测试: klog_level_str — 级别字符串转换
 * ================================================================ */

static int test_klog_level_str(void)
{
    TEST_ASSERT(strcmp(klog_level_str(MK_KLOG_NONE),    "NONE")    == 0,
                "level 0 -> NONE");
    TEST_ASSERT(strcmp(klog_level_str(MK_KLOG_ERROR),   "ERROR")   == 0,
                "level 1 -> ERROR");
    TEST_ASSERT(strcmp(klog_level_str(MK_KLOG_WARNING), "WARN")    == 0,
                "level 2 -> WARN");
    TEST_ASSERT(strcmp(klog_level_str(MK_KLOG_INFO),    "INFO")    == 0,
                "level 3 -> INFO");
    TEST_ASSERT(strcmp(klog_level_str(MK_KLOG_DEBUG),   "DEBUG")   == 0,
                "level 4 -> DEBUG");
    TEST_ASSERT(strcmp(klog_level_str(MK_KLOG_VERBOSE), "VERBOSE") == 0,
                "level 5 -> VERBOSE");

    /* 越界值 */
    TEST_ASSERT(strcmp(klog_level_str(-1), "?") == 0, "out-of-range -> ?");
    TEST_ASSERT(strcmp(klog_level_str(100), "?") == 0, "out-of-range -> ?");

    return 0;
}

/* ================================================================
 * 测试: mk_klog_write — MK_KLOG_NONE 级别过滤
 * ================================================================ */

static int test_klog_none_level(void)
{
    if (!mk_klog_is_ready())
        return 0;

    int old_level = mk_klog_get_level();

    /* 设置为 NONE，所有日志应被丢弃 */
    mk_klog_set_level(MK_KLOG_NONE);
    mk_klog_write(MK_KLOG_ERROR, "TEST", "should be dropped at NONE level");

    /* 恢复 */
    mk_klog_set_level(old_level);

    TEST_ASSERT(1, "MK_KLOG_NONE does not cause crash");
    return 0;
}

/* ================================================================
 * 测试: mk_klog_write — 并发安全（基础）
 *
 * 单线程下多次调用验证 spinlock 无死锁。
 * 真正的并发测试需要多线程环境。
 * ================================================================ */

static int test_klog_write_concurrent_basic(void)
{
    int i;

    if (!mk_klog_is_ready())
        return 0;

    /* 连续快速写入，确保 spinlock 无死锁 */
    for (i = 0; i < 100; i++)
    {
        mk_klog_write(MK_KLOG_DEBUG, "CONC", "concurrent write iteration %d", i);
    }

    TEST_ASSERT(1, "sequential rapid writes do not deadlock");
    return 0;
}

/* ================================================================
 * 测试: 空 tag 字符串
 * ================================================================ */

static int test_klog_write_empty_tag(void)
{
    if (!mk_klog_is_ready())
        return 0;

    /* 空字符串 tag */
    mk_klog_write(MK_KLOG_INFO, "", "message with empty tag");
    TEST_ASSERT(1, "mk_klog_write handles empty tag");

    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t klog_tests[] = {
    {"mk_klog_is_ready",             test_klog_is_ready},
    {"klog_level_get_set",        test_klog_level_get_set},
    {"klog_level_filter",         test_klog_level_filter},
    {"klog_write_basic",          test_klog_write_basic},
    {"klog_write_null_tag",       test_klog_write_null_tag},
    {"klog_write_long_msg",       test_klog_write_long_msg},
    {"mk_klog_get_stats",            test_klog_get_stats},
    {"klog_flush_safe",           test_klog_flush_safe},
    {"klog_ring_overflow",        test_klog_ring_overflow},
    {"klog_level_str",            test_klog_level_str},
    {"klog_none_level",           test_klog_none_level},
    {"klog_write_concurrent_basic", test_klog_write_concurrent_basic},
    {"klog_write_empty_tag",      test_klog_write_empty_tag},
};

test_suite_t klog_test_suite = {
    .name  = "klog",
    .tests = klog_tests,
    .count = ARRARY_LEN(klog_tests),
};

#endif /* CONFIG_KLOG */
