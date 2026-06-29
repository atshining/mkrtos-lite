/**
 * @file test_spawn.c
 * @brief posix_spawn 接口单元测试
 *
 * 测试范围：
 *  - posix_spawn_file_actions_init / destroy
 *  - posix_spawn_file_actions_addopen / addclose / adddup2
 *  - posix_spawn_file_actions overflow → ENOMEM
 *  - posix_spawnattr_init / destroy
 *  - NULL 参数错误处理
 *
 * 说明：
 *  - 实际的 posix_spawn() 系统调用需要 AppFS 中存在目标应用二进制，
 *    属于集成/硬件测试范畴，不在本单元测试中覆盖。
 *  - 若要测试完整的 spawn 流程，需在开发板上预置测试用的 app 二进制，
 *    并调用 posix_spawn() 验证 PID 返回和子进程正确执行。
 */

#include "test_fw.h"
#include <spawn.h>

/* ================================================================
 * 文件操作管理测试
 * ================================================================ */

/**
 * @brief 测试 posix_spawn_file_actions_init / destroy 正常流程
 */
static int test_fa_init_destroy(void)
{
    posix_spawn_file_actions_t fa;

    TEST_ASSERT_OK(posix_spawn_file_actions_init(&fa),
                   "fa_init");
    TEST_ASSERT_EQ(fa.count, 0,
                   "fa_init: count should be 0");
    TEST_ASSERT_OK(posix_spawn_file_actions_destroy(&fa),
                   "fa_destroy");
    return 0;
}

/**
 * @brief 测试添加 close 操作
 */
static int test_fa_addclose(void)
{
    posix_spawn_file_actions_t fa;

    posix_spawn_file_actions_init(&fa);
    TEST_ASSERT_OK(posix_spawn_file_actions_addclose(&fa, 0),
                   "fa_addclose fd=0");
    TEST_ASSERT_EQ(fa.count, 1,
                   "fa_addclose: count should be 1");
    TEST_ASSERT_EQ(fa.actions[0].type, POSIX_SPAWN_FCNTL_CLOSE,
                   "fa_addclose: type should be CLOSE");
    TEST_ASSERT_EQ(fa.actions[0].close_act.fildes, 0,
                   "fa_addclose: fildes should be 0");
    posix_spawn_file_actions_destroy(&fa);
    return 0;
}

/**
 * @brief 测试添加 open 操作
 */
static int test_fa_addopen(void)
{
    posix_spawn_file_actions_t fa;

    posix_spawn_file_actions_init(&fa);
    TEST_ASSERT_OK(posix_spawn_file_actions_addopen(&fa, 3,
                    "/dev/uart0", 2 /* O_RDWR */, 0),
                   "fa_addopen fd=3");
    TEST_ASSERT_EQ(fa.count, 1,
                   "fa_addopen: count should be 1");
    TEST_ASSERT_EQ(fa.actions[0].type, POSIX_SPAWN_FCNTL_OPEN,
                   "fa_addopen: type should be OPEN");
    TEST_ASSERT_EQ(fa.actions[0].open_act.fildes, 3,
                   "fa_addopen: fildes should be 3");
    TEST_ASSERT_EQ(fa.actions[0].open_act.oflag, 2,
                   "fa_addopen: oflag should be 2");
    posix_spawn_file_actions_destroy(&fa);
    return 0;
}

/**
 * @brief 测试添加 dup2 操作
 */
static int test_fa_adddup2(void)
{
    posix_spawn_file_actions_t fa;

    posix_spawn_file_actions_init(&fa);
    TEST_ASSERT_OK(posix_spawn_file_actions_adddup2(&fa, 1, 5),
                   "fa_adddup2 1->5");
    TEST_ASSERT_EQ(fa.count, 1,
                   "fa_adddup2: count should be 1");
    TEST_ASSERT_EQ(fa.actions[0].type, POSIX_SPAWN_FCNTL_DUP2,
                   "fa_adddup2: type should be DUP2");
    TEST_ASSERT_EQ(fa.actions[0].dup2_act.fildes, 1,
                   "fa_adddup2: fildes should be 1");
    TEST_ASSERT_EQ(fa.actions[0].dup2_act.newfildes, 5,
                   "fa_adddup2: newfildes should be 5");
    posix_spawn_file_actions_destroy(&fa);
    return 0;
}

/**
 * @brief 测试混合添加多种操作
 */
static int test_fa_mixed_ops(void)
{
    posix_spawn_file_actions_t fa;

    posix_spawn_file_actions_init(&fa);

    /* 关闭 stdin */
    TEST_ASSERT_OK(posix_spawn_file_actions_addclose(&fa, 0),
                   "fa_mixed: addclose");
    /* 打开新文件到 fd 3 */
    TEST_ASSERT_OK(posix_spawn_file_actions_addopen(&fa, 3,
                    "/dev/uart0", 2, 0),
                   "fa_mixed: addopen");
    /* dup2: fd 1 → fd 0 (stdout 覆盖 stdin) */
    TEST_ASSERT_OK(posix_spawn_file_actions_adddup2(&fa, 1, 0),
                   "fa_mixed: adddup2");

    TEST_ASSERT_EQ(fa.count, 3, "fa_mixed: count should be 3");

    /* 验证操作顺序 */
    TEST_ASSERT_EQ(fa.actions[0].type, POSIX_SPAWN_FCNTL_CLOSE,
                   "fa_mixed: [0] should be CLOSE");
    TEST_ASSERT_EQ(fa.actions[1].type, POSIX_SPAWN_FCNTL_OPEN,
                   "fa_mixed: [1] should be OPEN");
    TEST_ASSERT_EQ(fa.actions[2].type, POSIX_SPAWN_FCNTL_DUP2,
                   "fa_mixed: [2] should be DUP2");

    posix_spawn_file_actions_destroy(&fa);
    return 0;
}

/**
 * @brief 测试超过最大操作数的溢出保护
 */
static int test_fa_overflow(void)
{
    posix_spawn_file_actions_t fa;

    posix_spawn_file_actions_init(&fa);

    /* 填满到 POSIX_SPAWN_FILE_ACTIONS_MAX (8) */
    for (int i = 0; i < POSIX_SPAWN_FILE_ACTIONS_MAX; i++)
    {
        int r = posix_spawn_file_actions_addclose(&fa, i);
        TEST_ASSERT_EQ(r, 0, "fa_overflow: fill should succeed");
    }
    TEST_ASSERT_EQ(fa.count, POSIX_SPAWN_FILE_ACTIONS_MAX,
                   "fa_overflow: count should be MAX");

    /* 第 9 个应该失败并设置 ENOMEM */
    errno = 0;
    int r = posix_spawn_file_actions_addclose(&fa, 99);
    TEST_ASSERT_EQ(r, -1, "fa_overflow: should return -1");
    TEST_ASSERT_EQ(errno, ENOMEM, "fa_overflow: errno should be ENOMEM");
    TEST_ASSERT_EQ(fa.count, POSIX_SPAWN_FILE_ACTIONS_MAX,
                   "fa_overflow: count unchanged after overflow");

    posix_spawn_file_actions_destroy(&fa);
    return 0;
}

/* ================================================================
 * 属性管理测试
 * ================================================================ */

/**
 * @brief 测试 posix_spawnattr_init / destroy 正常流程
 */
static int test_attr_init_destroy(void)
{
    posix_spawnattr_t attr;

    TEST_ASSERT_OK(posix_spawnattr_init(&attr), "attr_init");
    TEST_ASSERT_EQ(attr.flags, 0, "attr_init: flags should be 0");
    TEST_ASSERT_EQ(attr.reserved, 0, "attr_init: reserved should be 0");

    /* 设置 flag 后 destroy 应清空 */
    attr.flags = POSIX_SPAWN_RESETIDS;
    TEST_ASSERT_OK(posix_spawnattr_destroy(&attr), "attr_destroy");
    TEST_ASSERT_EQ(attr.flags, 0, "attr_destroy: flags should be 0");

    return 0;
}

/* ================================================================
 * NULL 参数错误处理
 * ================================================================ */

/**
 * @brief 测试 NULL 参数返回 EINVAL
 */
static int test_null_params(void)
{
    int r;

    /* posix_spawn_file_actions_* */
    errno = 0;
    r = posix_spawn_file_actions_init(NULL);
    TEST_ASSERT_EQ(r, -1, "null_fa_init: should return -1");
    TEST_ASSERT_EQ(errno, EINVAL, "null_fa_init: errno should be EINVAL");

    errno = 0;
    r = posix_spawn_file_actions_destroy(NULL);
    TEST_ASSERT_EQ(r, -1, "null_fa_destroy: should return -1");
    TEST_ASSERT_EQ(errno, EINVAL, "null_fa_destroy: errno should be EINVAL");

    errno = 0;
    r = posix_spawn_file_actions_addclose(NULL, 0);
    TEST_ASSERT_EQ(r, -1, "null_fa_addclose: should return -1");
    TEST_ASSERT_EQ(errno, EINVAL, "null_fa_addclose: errno should be EINVAL");

    /* addopen with NULL path */
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    errno = 0;
    r = posix_spawn_file_actions_addopen(&fa, 0, NULL, 0, 0);
    TEST_ASSERT_EQ(r, -1, "null_path_addopen: should return -1");
    TEST_ASSERT_EQ(errno, EINVAL, "null_path_addopen: errno should be EINVAL");
    posix_spawn_file_actions_destroy(&fa);

    errno = 0;
    r = posix_spawn_file_actions_adddup2(NULL, 0, 1);
    TEST_ASSERT_EQ(r, -1, "null_fa_adddup2: should return -1");
    TEST_ASSERT_EQ(errno, EINVAL, "null_fa_adddup2: errno should be EINVAL");

    /* posix_spawnattr_* */
    errno = 0;
    r = posix_spawnattr_init(NULL);
    TEST_ASSERT_EQ(r, -1, "null_attr_init: should return -1");
    TEST_ASSERT_EQ(errno, EINVAL, "null_attr_init: errno should be EINVAL");

    errno = 0;
    r = posix_spawnattr_destroy(NULL);
    TEST_ASSERT_EQ(r, -1, "null_attr_destroy: should return -1");
    TEST_ASSERT_EQ(errno, EINVAL, "null_attr_destroy: errno should be EINVAL");

    return 0;
}

/* ================================================================
 * 类型大小验证（编译时保证内核/用户态二进制兼容）
 * ================================================================ */

/**
 * @brief 验证关键类型大小和 POSIX 常量值
 */
static int test_type_sizes(void)
{
    /* posix_spawnattr_t: 2 个 short = 4 bytes */
    TEST_ASSERT_EQ(sizeof(posix_spawnattr_t), 4,
                   "sizeof(posix_spawnattr_t) should be 4");

    /* 操作码常量与实际枚举一致 */
    TEST_ASSERT_EQ(POSIX_SPAWN_FCNTL_OPEN, 0,
                   "POSIX_SPAWN_FCNTL_OPEN should be 0");
    TEST_ASSERT_EQ(POSIX_SPAWN_FCNTL_CLOSE, 1,
                   "POSIX_SPAWN_FCNTL_CLOSE should be 1");
    TEST_ASSERT_EQ(POSIX_SPAWN_FCNTL_DUP2, 2,
                   "POSIX_SPAWN_FCNTL_DUP2 should be 2");

    /* 属性 flag 常量 */
    TEST_ASSERT_EQ(POSIX_SPAWN_RESETIDS, 0x01,
                   "POSIX_SPAWN_RESETIDS");
    TEST_ASSERT_EQ(POSIX_SPAWN_SETPGROUP, 0x02,
                   "POSIX_SPAWN_SETPGROUP");
    TEST_ASSERT_EQ(POSIX_SPAWN_SETSIGDEF, 0x04,
                   "POSIX_SPAWN_SETSIGDEF");
    TEST_ASSERT_EQ(POSIX_SPAWN_SETSIGMASK, 0x08,
                   "POSIX_SPAWN_SETSIGMASK");

    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static const test_case_t s_spawn_tests[] = {
    TEST_CASE(test_fa_init_destroy),
    TEST_CASE(test_fa_addclose),
    TEST_CASE(test_fa_addopen),
    TEST_CASE(test_fa_adddup2),
    TEST_CASE(test_fa_mixed_ops),
    TEST_CASE(test_fa_overflow),
    TEST_CASE(test_attr_init_destroy),
    TEST_CASE(test_null_params),
    TEST_CASE(test_type_sizes),
};

const test_suite_t g_suite_spawn = {
    .name  = "posix_spawn",
    .tests = s_spawn_tests,
    .count = sizeof(s_spawn_tests) / sizeof(s_spawn_tests[0]),
};
