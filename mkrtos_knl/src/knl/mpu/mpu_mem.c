

#include <types.h>
#include <err.h>
#include <kmem.h>
#include <task.h>

// void *mpu_ram_alloc(task_t *task, size_t ram_size, int mem_block)
// {
// #if CONFIG_MPU_VERSION == 1
//     umword_t pre_alloc_addr;
//     struct mem_heap *heap = NULL;
//     // umword_t status = cpulock_lock();
// again_alloc:
//     heap = mm_get_free_raw(mem_block, heap, ram_size, &pre_alloc_addr);
//     if (!heap)
//     {
//         // cpulock_set(status);
//         printk("The system is low on memory.\n");
//         // mm_trace();
//         return NULL;
//     }

//     umword_t need_align;
//     umword_t alloc_addr;

//     if (mpu_calc(task, pre_alloc_addr, ram_size,
//                  &need_align, &alloc_addr) == FALSE)
//     {
//         // cpulock_set(status);
//         printk("The MPU area is exhausted.");
//         return NULL;
//     }

//     void *ram = mm_limit_alloc_align_raw(mem_block, r_limit, ram_size, need_align);
//     if (!ram)
//     {
//         // cpulock_set(status);
//         printk("The system is low on memory.\n");
//         return NULL;
//     }

//     //!< 申请的地址与预分配的地址不同
//     if (ram != (void *)alloc_addr)
//     {
//         // cpulock_set(status);
//         printk("Again.\n");
//         mm_limit_free_align_raw(mem_block, r_limit, ram, need_align);
//         heap = heap->next;
//         goto again_alloc;
//     }
//     // cpulock_set(status);
//     return ram;
// #elif CONFIG_MPU_VERSION == 2
//     region_info_t *region;

//     void *ram = mm_limit_alloc_align_raw(mem_block, r_limit, ram_size + MPU_ALIGN_SIZE, MPU_ALIGN_SIZE);
//     if (!ram)
//     {
//         printk("The system is low on memory.\n");
//         return NULL;
//     }
//     region = vma_alloc_pt_region(task);
//     if (!region)
//     {
//         mm_limit_free_align_raw(mem_block, r_limit, ram, ram_size + MPU_ALIGN_SIZE);
//         return NULL;
//     }
//     region->block_start_addr = (umword_t)ram;
//     region->start_addr = (umword_t)ram;
//     region->block_size = 0;
//     region->size = ram_size + MPU_ALIGN_SIZE;
//     mpu_calc_regs(region, region->block_start_addr, (ram_size + MPU_ALIGN_SIZE) & (~(MPU_ALIGN_SIZE - 1)), REGION_RWX, region->region);
//     return ram;
// #endif
// }
