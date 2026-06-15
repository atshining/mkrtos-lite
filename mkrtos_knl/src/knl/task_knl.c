#include <task.h>
#include <thread.h>
#include <assert.h>
#include <printk.h>
#include <arch.h>
#include <test.h>
#if IS_ENABLED(CONFIG_SHELL)
extern void shell_thread(void *arg);
#endif
static task_t *knl_task;
static thread_t *knl_thread;

static void idle(void *arg)
{
    (void)arg;
    assert((umword_t)arg == 0xdeaddead);
    printk("Idle thread running\n");
    // run_all_tests();
#if IS_ENABLED(CONFIG_SHELL)
    /*
     * 启动 Letter Shell 交互式命令行。
     * shellTask() 内部有 while(1)，永不返回。
     * Shell 线程复用 idle 线程优先级（最低），可被其他线程抢占。
     */
    shell_thread(NULL);
#else
    /*
     * Full tickless idle: SysTick 始终 one-shot，按需唤醒。
     * 无事件时 SysTick 关闭，仅由其他 IRQ 唤醒，然后
     * thread_schedule()（在 ISR 中）或 PendSV 切换到就绪线程。
     */
    while (1)
    {
        cpu_sleep();
    }
#endif
}

void knl_task_init(void)
{
    bool_t ret;
    char resv[128] = {0}; // 下面会重用内核栈空间，这里留一块出来，防止修改时破坏到了运行栈

    printk(resv);
    knl_task = task_create();
    assert(knl_task != NULL);

    knl_thread = thread_create_without_stack(0);
    assert(knl_thread != NULL);

    assert(!((umword_t)_sstack & (8 - 1))); // 8字节对齐

    // set knl thread stack.
    knl_thread->k_stack = _sstack;
    knl_thread->k_stack_size = (char *)_estack - (char *)_sstack;

    task_attach_thread(knl_task, knl_thread);
    thread_knl_ef_set(knl_thread, idle, (umword_t)0xdeaddead);
    thread_set_state(knl_thread, THREAD_READY);
    ret = scheduler_add(&knl_thread->sche);
    if (ret)
    {
        scheduler_next();
    }
    sys_startup();
    thread_sche_arch_direct();
    sti(); // 打开终端，允许调度
}
