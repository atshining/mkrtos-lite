
#include <auto_call.h>
#include <printk.h>
#include <task_knl.h>
#include <test.h>


void start_kernel(void *boot_info)
{
    cli();
    arch_set_boot_info(boot_info);
    scheduler_init();
    kobject_list_init();
    arch_init();

    knl_task_init();
    while (1)
    {
    }
}
