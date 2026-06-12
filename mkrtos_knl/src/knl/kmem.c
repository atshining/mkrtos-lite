

#include <types.h>
#include <mm_chain.h>

static mem_t kmem;

void kmem_init(void)
{
    mem_init(&kmem);
    // mem_heap_add(&kmem, (void *)KERNEL_HEAP_START, KERNEL_HEAP_SIZE);
    // TODO: 这块内存应该由bootloader分配
}

void *kmem_alloc(size_t size)
{
    return mem_alloc(&kmem, size);
}
void kmem_free(void *mem)
{
    mem_free(&kmem, mem);
}

void *kmem_alloc_align(size_t size, size_t align)
{
    return mem_alloc_align(&kmem, size, align);
}
void kmem_free_align(void *mem)
{
    mem_free_align(&kmem, mem);
}
