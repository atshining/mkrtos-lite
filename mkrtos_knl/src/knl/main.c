
#include <auto_call.h>
#include <printk.h>
#include <task_knl.h>
#include <test.h>


void start_kernel(void *boot_info)
{
    cli();
    mk_arch_set_boot_info(boot_info);
    mk_scheduler_init();
    mk_kobject_list_init();
    mk_arch_init();

    mk_knl_task_init();
    while (1)
    {
    }
}
