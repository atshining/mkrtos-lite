/**
 * @file main.c
 * @brief 多线程用户态故障测试程序
 *
 * 创建 2 个用户态线程（均在当前 task 中）：
 *   - 后台线程: 死循环打印计数器
 *   - 主线程:   延迟后故意访问非法地址触发 MemManage Fault
 *
 * 验证内核 "kill user task on fault" 机制能正确终止整个 task 的所有线程。
 *
 * 用法: exec fault_test.bin
 *
 * 预期输出:
 *   - "[bg: count=1]" "[bg: count=2]" ... (后台线程持续打印)
 *   - "Main thread triggering fault..."
 *   - (内核打印 MemManage Fault + CmBacktrace dump)
 *   - "*** Killing user task (pid=N) due to fault ***"
 *   - 后台线程停止打印（被 kill）
 *   - (Shell 提示符恢复)
 */

#include <stdio.h>
#include <unistd.h>
#include <thread.h>
#include <string.h>

/* 后台线程栈 — 8 字节对齐 */
static char bg_stack[1024] __attribute__((aligned(8)));

static volatile int bg_count = 0;

/**
 * @brief 后台线程 — 死循环打印计数器
 *
 * 使用 O_NONBLOCK write 直接写串口。若用 printf，
 * 内部缓冲可能与主线程竞争。
 */
static void bg_thread(void *arg)
{
    (void)arg;

    while (1)
    {
        bg_count++;
        printf("[bg: count=%d]\n", bg_count);

        /* 睡眠 300ms，减少串口输出量 */
        usleep(300000);
    }
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    printf("\n");
    printf("========================================\n");
    printf("  MKRTOS Multi-Thread Fault Test\n");
    printf("========================================\n");
    printf("  Creating background thread...\n");

    int tid = thread_create(bg_thread, bg_stack, sizeof(bg_stack), NULL);
    printf("  Background thread created: tid=%d\n", tid);

    /* 等待后台线程运行几轮 */
    printf("  Waiting 2 seconds for bg thread...\n\n");
    usleep(2000000);

    printf("Main thread triggering fault now!\n");

    /*
     * 故意向非法地址写入，触发 MemManage Fault (MPU 保护)。
     * 内核 fault handler 应：
     *   1. 打印故障诊断
     *   2. 杀死本 task 的所有线程（bg_thread + main）
     *   3. PendSV 切换 → shell 恢复
     */
    *(volatile int *)0xDEADBEEF = 0xBAD;

    /* 不应到达此处 */
    printf("FAIL: should not reach here!\n");
    return 1;
}
