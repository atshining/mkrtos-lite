/**
 * @file main.c
 * @brief spawn_child — 被 posix_spawn 启动的简单子进程
 *
 * 功能：
 *  - 打印 argc/argv 以验证参数传递
 *  - 检查 fd 0/1/2 是否正常（stdin/stdout/stderr）
 *  - 通过 thread_exit() 干净退出
 */

#include <stdio.h>
#include <unistd.h>
#include <thread.h>

int main(int argc, char *argv[])
{
    printf("\n=== [spawn_child] Hello from child process! ===\n");
    printf("  argc = %d\n", argc);

    for (int i = 0; i < argc && argv[i]; i++)
        printf("  argv[%d] = \"%s\"\n", i, argv[i]);

    /* 验证标准 fd 是否打开 */
    printf("  fd 0 (stdin)  = %s\n", write(0, "", 0) >= 0 ? "OK" : "FAIL");
    printf("  fd 1 (stdout) = %s\n", write(1, "", 0) >= 0 ? "OK" : "FAIL");
    printf("  fd 2 (stderr) = %s\n", write(2, "", 0) >= 0 ? "OK" : "FAIL");

    printf("=== [spawn_child] Exiting cleanly ===\n\n");

    /* 主线程退出 → task 资源全部释放 */
    thread_exit();

    /* never reaches here */
    return 0;
}
