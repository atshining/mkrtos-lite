

#include <types.h>
#include <mm_chain.h>
#include <boot_info.h>
#include <arch.h>
#include <auto_call.h>
static mk_mem_t mem_manage[MEM_NODES_NUM];

void mk_kmem_init(void)
{
    mk_boot_info_t *info;

    info = mk_arch_get_boot_info();
    for (int i = 0; i < info->mem.mem_num; i++)
    {
        mk_mem_init(&mem_manage[i]);
        if ((addr_t)_ebss >= info->mem.mem_list[i].addr && (addr_t)_ebss < info->mem.mem_list[i].addr + info->mem.mem_list[i].size)
        {
            /*该内存与系统共用，需要吧系统用到的内存扣掉*/
            mk_mem_heap_add(&mem_manage[i], (void *)_ebss, info->mem.mem_list[i].size - ((umword_t)_ebss - (umword_t)_sdata));
        }
        else
        {
            mk_mem_heap_add(&mem_manage[i], (void *)info->mem.mem_list[i].addr, info->mem.mem_list[i].size);
        }
    }
}
MK_INIT_LOW_HARD(mk_kmem_init);

void *mk_kmem_alloc(size_t size)
{
    return mk_mem_alloc(&mem_manage[0], size);
}
void mk_kmem_free(void *mem)
{
    mk_mem_free(&mem_manage[0], mem);
}

void *mk_kmem_alloc_align(size_t size, size_t align)
{
    return mk_mem_alloc_align(&mem_manage[0], size, align);
}
void mk_kmem_free_align(void *mem)
{
    mk_mem_free_align(&mem_manage[0], mem);
}

struct mk_mem_heap *mk_kmem_get_free(struct mk_mem_heap *next,
                               int32_t hope_size, uint32_t *ret_addr)
{
    return mk_mem_get_free(&mem_manage[0], next, hope_size, ret_addr);
}

struct mk_mem_heap *mk_kmem_get_free_next(struct mk_mem_heap *next,
                                    int32_t hope_size, uint32_t *ret_addr,
                                    struct mk_mem_heap **out_next)
{
    return mk_mem_get_free_next(&mem_manage[0], next, hope_size,
                             ret_addr, out_next);
}

void mk_kmem_trace(void)
{
    mk_mem_trace(&mem_manage[0]);
}
