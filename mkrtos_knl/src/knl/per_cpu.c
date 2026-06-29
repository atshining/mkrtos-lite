
#include <per_cpu.h>
#include <types.h>
#include <string.h>
#include <assert.h>
#include <auto_call.h>
#if IS_ENABLED(CONFIG_SMP)
extern char _pre_cpu_data_start[];
extern char _pre_cpu_data_end[];

static void *pre_cpu_data;
static mword_t pre_cpu_data_size;

void mk_per_cpu_init(void)
{
    mword_t data_size = (addr_t)_pre_cpu_data_end - (addr_t)_pre_cpu_data_start;
    pre_cpu_data_size = ALIGN(data_size, PAGE_SIZE);

    mk_printk("pre_cpu data's size is %d bytes.\n", data_size);
    mk_printk("pre_cpu data's alloc size is %d bytes.\n", pre_cpu_data_size);
    if (pre_cpu_data_size)
    {
        pre_cpu_data = buddy_alloc(buddy_get_alloter(),
                                   pre_cpu_data_size * CONFIG_CPU);
        assert(pre_cpu_data);
        memset(pre_cpu_data, 0, pre_cpu_data_size * CONFIG_CPU);
    }
}
bool_t mk_per_cpu_is_init(void)
{
    return !!pre_cpu_data;
}

MK_INIT_KOBJ_MEM(mk_per_cpu_init);

#else
void mk_per_cpu_init(void)
{
}
MK_INIT_KOBJ_MEM(mk_per_cpu_init);
bool_t mk_per_cpu_is_init(void)
{
    return TRUE;
}
#endif
void *mk_per_cpu_get_var_cpu(uint32_t cpu_inx, void *mem_addr)
{
#if IS_ENABLED(CONFIG_SMP)
    mword_t offset = (addr_t)mem_addr - (addr_t)_pre_cpu_data_start;

    return (void *)((addr_t)pre_cpu_data +
                    offset + cpu_inx * pre_cpu_data_size);
#else
    assert(cpu_inx == 0);
    return mem_addr;
#endif
}
void *mk_per_cpu_get_cpu_var(uint32_t cpu_inx, void *mem_addr)
{
    assert(cpu_inx < CONFIG_CPU);
    return mk_per_cpu_get_var_cpu(cpu_inx, mem_addr);
}
void *mk_per_cpu_get_current_cpu_var(void *mem_addr)
{
    return mk_per_cpu_get_var_cpu(mk_arch_get_current_cpu_id(), mem_addr);
}
