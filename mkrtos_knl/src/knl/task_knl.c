#include <task.h>
#include <thread.h>
#include <assert.h>
#include <printk.h>
#include <arch.h>
#include <test.h>
#include <auto_call.h>
#include <klog.h>

extern void sched_reap_zombies(void);
#if IS_ENABLED(CONFIG_SHELL)
extern void shell_thread(void *arg);
#endif
static mk_task_t knl_task;
__attribute__((aligned(8))) mk_thread_t knl_thread;
static mk_thread_t *idel_thread;

static void print_mkrtos_info(void)
{
    static const char *start_info[] = {
        " _____ ______   ___  __    ________  _________  ________  ________      \r\n",
        "|\\   _ \\  _   \\|\\  \\|\\  \\ |\\   __  \\|\\___   ___\\\\   __  \\|\\   ____\\     \r\n",
        "\\ \\  \\\\\\__\\ \\  \\ \\  \\/  /|\\ \\  \\|\\  \\|___ \\  \\_\\ \\  \\|\\  \\ \\  \\___|_    \r\n",
        " \\ \\  \\\\|__| \\  \\ \\   ___  \\ \\   _  _\\   \\ \\  \\ \\ \\  \\\\\\  \\ \\_____  \\   \r\n",
        "  \\ \\  \\    \\ \\  \\ \\  \\\\ \\  \\ \\  \\\\  \\|   \\ \\  \\ \\ \\  \\\\\\  \\|____|\\  \\  \r\n",
        "   \\ \\__\\    \\ \\__\\ \\__\\\\ \\__\\ \\__\\\\ _\\    \\ \\__\\ \\ \\_______\\____\\_\\  \\ \r\n",
        "    \\|__|     \\|__|\\|__| \\|__|\\|__|\\|__|    \\|__|  \\|_______|\\_________\\\r\n",
        "                                                            \\|_________|\r\n",
        "Compile Time:" __DATE__ " " __TIME__ "\r\n",
    };
    for (umword_t i = 0; i < sizeof(start_info) / sizeof(void *); i++)
    {
        mk_printk(start_info[i]);
    }
}

static void idle(void *arg)
{
    assert((umword_t)arg == 0xdeaddead);

    while (1)
    {
        sched_reap_zombies();
        /*
         * TODO: mk_task_reap_dead() 在 mk_task_sync_cleanup → mk_mutex_destroy
         * → mk_thread_schedule() 路径中触发 scheduler.c:170 断言。
         * 待调查 mk_mutex_destroy 内部调度器交互问题后启用。
         */
        mk_task_reap_dead();

        /*
         * WFI 安全条件：
         * 1. 无同优先级就绪线程（不会饿死其他线程）
         * 2. SysTick 未武装（没有未到期的定时器/时间片事件，
         *    否则 WFI 会停掉 HCLK → SysTick 冻结 → 事件永不触发）
         */
        if (!mk_scheduler_same_prio_ready() && !mk_systick_is_armed())
            cpu_sleep();
        else
            mk_thread_schedule();
    }
}
// #include <app.h>
static void init(void *arg)
{
    (void)arg;

#if IS_ENABLED(CONFIG_KLOG)
    mk_klog_set_drop_when_full(TRUE);
#endif
    mk_sys_auto_call_init();
    mk_printk("mkrtos init done..\n");
    mk_printk("mkrtos running..\n");
    print_mkrtos_info();
    idel_thread = mk_thread_create_run(1024 + 512, 0, idle, (void *)0xdeaddead);
    assert(idel_thread);
    mk_kobject_set_name(&idel_thread->kobj, "idle");
#if IS_ENABLED(CONFIG_KLOG)
    mk_klog_set_drop_when_full(FALSE);
#endif
#if CONFIG_SHM_POOL_SIZE > 0
    /* 内核任务运行在特权模式，直接标记 shm 池已映射 */
    knl_task.mem.shm_pool_mapped = TRUE;
#endif

    // char *argv[] = {
    //     "test.bin",
    //     NULL,
    // };
    // mk_app_lunch("test.bin", 1, argv);
    // run_all_tests();
#if IS_ENABLED(CONFIG_SHELL)
    /*
     * 启动 Letter Shell 交互式命令行。
     * shellTask() 内部有 while(1)，永不返回。
     * Shell 线程复用 idle 线程优先级（最低），可被其他线程抢占。
     */
    shell_thread(NULL);
#else
    while (1)
    {
        cpu_sleep();
    }
#endif
}

void mk_knl_task_init(void)
{
    int ret;
    char resv[128] = {0}; // 下面会重用内核栈空间，这里留一块出来，防止修改时破坏到了运行栈

    mk_printk(resv);
    ret = mk_task_init(&knl_task, FALSE);
    assert(ret >= 0);

    ret = mk_thread_init(&knl_thread, 0, FALSE);
    assert(ret >= 0);
    mk_thread_assign_tid(&knl_thread);
    assert(knl_thread.tid >= 0);
    mk_kobject_set_name(&knl_thread.kobj, "init");

    assert(!((umword_t)_sstack & (8 - 1))); // 8字节对齐

    // set knl thread stack.
    knl_thread.k_stack = _sstack;
    knl_thread.k_stack_size = (char *)_estack - (char *)_sstack;

    mk_task_attach_thread(&knl_task, &knl_thread);
    mk_thread_set_state(&knl_thread, MK_THREAD_READY);
    ret = mk_scheduler_add(&knl_thread.sche);
    if (ret)
    {
        mk_scheduler_next();
    }
    mk_sys_startup();
    thread_knl_ef_set(&knl_thread, init, (umword_t)0xdeaddead);
    thread_sche_arch();
    sti(); // 打开终端，允许调度
}
