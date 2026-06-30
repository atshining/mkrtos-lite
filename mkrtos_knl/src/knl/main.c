
#include <auto_call.h>
#include <printk.h>
#include <task_knl.h>
#include <task.h>
#include <test.h>


void start_kernel(void *boot_info)
{
    cli();
    mk_arch_init();
    mk_arch_set_boot_info(boot_info);
    mk_scheduler_init();
    mk_kobject_list_init();


    /*
     * PID 管理器必须在 mk_knl_task_init() 之前初始化。
     * 放在 mk_arch_init() 之后，确保 SystemInit（时钟、FPU）已完成。
     */
    mk_pid_manager_init();

    mk_knl_task_init();
    while (1)
    {
    }
}
