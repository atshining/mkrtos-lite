

#include <types.h>
#include <mm_chain.h>
#include <boot_info.h>
#include <arch.h>
#include <auto_call.h>
#include <export_sym.h>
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

void mk_kmem_lock(void)
{
    mk_mem_lock(&mem_manage[0]);
}

void mk_kmem_unlock(void)
{
    mk_mem_unlock(&mem_manage[0]);
}

struct mk_mem_heap *mk_kmem_get_free_next_locked(struct mk_mem_heap *next,
    int32_t hope_size, uint32_t *ret_addr, uint32_t *ret_size,
    struct mk_mem_heap **out_next)
{
    return mk_mem_get_free_next_locked(&mem_manage[0], next, hope_size,
                                ret_addr, ret_size, out_next);
}

void *mk_kmem_alloc_align_locked(size_t size, size_t align)
{
    return mk_mem_alloc_align_locked(&mem_manage[0], (uint32_t)size, (uint32_t)align, NULL);
}

void *mk_kmem_alloc_from_block_offset_locked(uint32_t block_data_addr,
                                              size_t size, uint32_t offset)
{
    return mk_mem_alloc_from_block_offset_locked(&mem_manage[0], block_data_addr,
                                                  (uint32_t)size, offset);
}

size_t mk_kmem_get_free_size_locked(void)
{
    return mk_mem_get_free_size_locked(&mem_manage[0]);
}

void mk_kmem_trace_locked(void)
{
    mk_mem_trace_locked(&mem_manage[0]);
}

void mk_kmem_trace(void)
{
    mk_mem_trace(&mem_manage[0]);
}

size_t mk_kmem_get_free_size(void)
{
    size_t free_size;
    mk_mem_lock(&mem_manage[0]);
    free_size = mk_mem_get_free_size_locked(&mem_manage[0]);
    mk_mem_unlock(&mem_manage[0]);
    return free_size;
}

void mk_kmem_info(size_t *total, size_t *free)
{
    mk_mem_info(&mem_manage[0], total, free);
}

void *mk_kmem_alloc_named(size_t size, const char *name)
{
    return mk_mem_alloc_named(&mem_manage[0], (uint32_t)size, name);
}

void *mk_kmem_alloc_align_named(size_t size, size_t align, const char *name)
{
    return mk_mem_alloc_align_named(&mem_manage[0], (uint32_t)size, (uint32_t)align, name);
}

MK_EXPORT_SYMBOL(mk_kmem_alloc);
MK_EXPORT_SYMBOL(mk_kmem_free);
