

#include <types.h>
#include <mm_chain.h>
#include <boot_info.h>
#include <arch.h>
#include <auto_call.h>
static mem_t mem_manage[MEM_NODES_NUM];

void kmem_init(void)
{
    boot_info_t *info;

    info = arch_get_boot_info();
    for (int i = 0; i < info->mem.mem_num; i++)
    {
        mem_init(&mem_manage[i]);
        if ((addr_t)_ebss >= info->mem.mem_list[i].addr && (addr_t)_ebss < info->mem.mem_list[i].addr + info->mem.mem_list[i].size)
        {
            /*该内存与系统共用，需要吧系统用到的内存扣掉*/
            mem_heap_add(&mem_manage[i], (void *)_ebss, info->mem.mem_list[i].size - ((umword_t)_ebss - (umword_t)_sdata));
        }
        else
        {
            mem_heap_add(&mem_manage[i], (void *)info->mem.mem_list[i].addr, info->mem.mem_list[i].size);
        }
    }
}
INIT_LOW_HARD(kmem_init);

void *kmem_alloc(size_t size)
{
    return mem_alloc(&mem_manage[0], size);
}
void kmem_free(void *mem)
{
    mem_free(&mem_manage[0], mem);
}

void *kmem_alloc_align(size_t size, size_t align)
{
    return mem_alloc_align(&mem_manage[0], size, align);
}
void kmem_free_align(void *mem)
{
    mem_free_align(&mem_manage[0], mem);
}

struct mem_heap *kmem_get_free(struct mem_heap *next,
                               int32_t hope_size, uint32_t *ret_addr)
{
    return mem_get_free(&mem_manage[0], next, hope_size, ret_addr);
}

struct mem_heap *kmem_get_free_next(struct mem_heap *next,
                                    int32_t hope_size, uint32_t *ret_addr,
                                    struct mem_heap **out_next)
{
    return mem_get_free_next(&mem_manage[0], next, hope_size,
                             ret_addr, out_next);
}

void kmem_trace(void)
{
    mem_trace(&mem_manage[0]);
}
