/**
 * @file main.c
 * @brief spawn_parent — posix_spawn 功能演示
 *
 * 演示 posix_spawn 以下功能：
 *  1. 基本 spawn（无 file_actions，无 attr）
 *  2. file_actions: addclose  — 关闭子进程 stdin
 *  3. file_actions: addopen   — 为子进程打开设备文件
 *  4. file_actions: adddup2   — 重定向子进程 fd
 *  5. 获取子进程 PID
 *  6. 检查 spawn 失败路径（非法 app 名 → errno）
 *
 * 被 spawn 的子进程为 "spawn_child.bin"（需已在 AppFS 中）。
 */

#include <stdio.h>
#include <unistd.h>
#include <spawn.h>
#include <thread.h>
#include <string.h>

/* ---- 辅助：打印分隔线 ---- */
static void print_sep(const char *title)
{
    printf("\n--- %s ---\n", title);
}

/* ================================================================
 * Test 1 — 基本 spawn（无 file_actions）
 * ================================================================ */
static void test_spawn_simple(void)
{
    print_sep("Test 1: Simple spawn");
    pid_t pid;
    char *argv[] = { "spawn_child.bin", "--simple", "hello", NULL };

    int ret = posix_spawn(&pid, "spawn_child.bin",
                          NULL, NULL, argv, NULL);
    if (ret == 0)
        printf("  [OK] Spawned child PID = %d\n", (int)pid);
    else
        printf("  [FAIL] posix_spawn returned %d, errno = %d\n", ret, errno);
}

/* ================================================================
 * Test 2 — spawn + file_actions: addclose
 *
 * 关闭子进程 stdin (fd 0)，子进程将检测到 fd 0 无效。
 * ================================================================ */
static void test_spawn_close_stdin(void)
{
    print_sep("Test 2: Spawn with addclose (stdin)");
    pid_t pid;
    posix_spawn_file_actions_t fa;

    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addclose(&fa, 0);  /* 关闭 stdin */

    char *argv[] = { "spawn_child.bin", "--no-stdin", NULL };
    int ret = posix_spawn(&pid, "spawn_child.bin",
                          &fa, NULL, argv, NULL);
    if (ret == 0)
        printf("  [OK] Spawned child PID = %d (stdin closed)\n", (int)pid);
    else
        printf("  [FAIL] posix_spawn returned %d, errno = %d\n", ret, errno);

    posix_spawn_file_actions_destroy(&fa);
}

/* ================================================================
 * Test 3 — spawn + file_actions: adddup2
 *
 * 将子进程 stdout (fd 1) 重定向到 stderr (fd 2)。
 * 子进程 print to fd 1 和 fd 2 会输出到同一个设备。
 * ================================================================ */
static void test_spawn_dup2(void)
{
    print_sep("Test 3: Spawn with adddup2 (stdout → stderr)");
    pid_t pid;
    posix_spawn_file_actions_t fa;

    posix_spawn_file_actions_init(&fa);
    /* Step 1: 备份 stderr (fd 2) → fd 3 */
    posix_spawn_file_actions_adddup2(&fa, 2, 3);
    /* Step 2: 将 fd 3 (原 stderr 的副本) 复制到 stdout (fd 1)
     *         → 子进程 stdout 和 stderr 指向同一设备 */
    posix_spawn_file_actions_adddup2(&fa, 3, 1);

    char *argv[] = { "spawn_child.bin", "--dup2-test", NULL };
    int ret = posix_spawn(&pid, "spawn_child.bin",
                          &fa, NULL, argv, NULL);
    if (ret == 0)
        printf("  [OK] Spawned child PID = %d (stdout→stderr)\n", (int)pid);
    else
        printf("  [FAIL] posix_spawn returned %d, errno = %d\n", ret, errno);

    posix_spawn_file_actions_destroy(&fa);
}

/* ================================================================
 * Test 4 — spawn 失败路径：非法 app 名
 * ================================================================ */
static void test_spawn_nonexistent(void)
{
    print_sep("Test 4: Spawn nonexistent app (expect ENOENT)");
    pid_t pid;
    char *argv[] = { "nonexistent_app", NULL };

    int ret = posix_spawn(&pid, "nonexistent_app",
                          NULL, NULL, argv, NULL);
    if (ret == -1)
        printf("  [OK] Correctly failed, errno = %d (expected ENOENT=2)\n",
               errno);
    else
        printf("  [FAIL] Should have failed but returned %d\n", ret);
}

/* ================================================================
 * Test 5 — 混合 file_actions：close + dup2 + open
 *
 * 关闭 fd 0 (stdin)，然后将 fd 1 (stdout) dup 到 fd 0，
 * 再打开 /dev/uart0 到 fd 4。
 * ================================================================ */
static void test_spawn_mixed_actions(void)
{
    print_sep("Test 5: Mixed file_actions");
    pid_t pid;
    posix_spawn_file_actions_t fa;

    posix_spawn_file_actions_init(&fa);
    /* 1. 关闭 stdin */
    posix_spawn_file_actions_addclose(&fa, 0);
    /* 2. stdout dup 到 stdin 位置 */
    posix_spawn_file_actions_adddup2(&fa, 1, 0);
    /* 3. 打开新 fd (到 /dev/uart0) */
    /* 注意: 嵌入式用 O_RDWR=2 */
    posix_spawn_file_actions_addopen(&fa, 4, "/dev/uart0", 2, 0);

    char *argv[] = { "spawn_child.bin", "--mixed-actions", "arg1", "arg2", NULL };
    int ret = posix_spawn(&pid, "spawn_child.bin",
                          &fa, NULL, argv, NULL);
    if (ret == 0)
        printf("  [OK] Spawned child PID = %d (mixed actions)\n", (int)pid);
    else
        printf("  [FAIL] posix_spawn returned %d, errno = %d\n", ret, errno);

    posix_spawn_file_actions_destroy(&fa);
}

/* ================================================================
 * Test 6 — posix_spawnp 兼容性测试
 *
 * 嵌入式 posix_spawnp 等同于 posix_spawn。
 * ================================================================ */
static void test_spawnp(void)
{
    print_sep("Test 6: posix_spawnp (same as posix_spawn)");
    pid_t pid;
    char *argv[] = { "spawn_child.bin", "--spawnp", NULL };

    int ret = posix_spawnp(&pid, "spawn_child.bin",
                           NULL, NULL, argv, NULL);
    if (ret == 0)
        printf("  [OK] Spawned child PID = %d (via spawnp)\n", (int)pid);
    else
        printf("  [FAIL] posix_spawnp returned %d, errno = %d\n", ret, errno);
}

/* ================================================================
 * main
 * ================================================================ */
int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    printf("\n");
    printf("========================================\n");
    printf("  MKRTOS posix_spawn Demo\n");
    printf("========================================\n");
    printf("  Target child app: spawn_child\n\n");

    /* 在 spawn 多个子进程前稍作等待，让之前可能残留的子进程完成清理 */
    usleep(500000);  /* 500ms */

    test_spawn_simple();
    usleep(300000);  /* 等子进程执行完毕 */

    test_spawn_close_stdin();
    usleep(300000);

    test_spawn_dup2();
    usleep(300000);

    test_spawn_nonexistent();
    usleep(200000);

    test_spawn_mixed_actions();
    usleep(300000);

    test_spawnp();
    usleep(300000);

    printf("\n========================================\n");
    printf("  Demo Complete\n");
    printf("========================================\n\n");

    /* 等待所有子进程彻底退出并回收 zombie */
    usleep(1000000);

    thread_exit();
    return 0;
}
