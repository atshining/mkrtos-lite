#include <task_mem.h>
#include <string.h>
#include <util.h>
#if IS_ENABLED(CONFIG_MPU)
#include <mpu_mem.h>
#endif

/*
 * 弱符号 — 板级代码可重定义以注入基线 MPU 区域（如 SRAM non-cacheable）
 */
__attribute__((weak)) void mpu_task_add_default_regions(mk_task_mem_t *mem)
{
    (void)mem;
    /* 默认无操作 */
}

void mk_task_mem_init(mk_task_mem_t *mem)
{
    memset(mem, 0, sizeof(mk_task_mem_t));
#if IS_ENABLED(CONFIG_MPU)
    mpu_task_add_default_regions(mem);
#endif
}

/**
 * @brief 清理任务的所有 MPU region slots
 *
 * 释放所有已分配的 region slot，清除硬件 MPU 寄存器。
 * 在 task 销毁前调用，防止 MPU region 资源泄漏。
 *
 * 注意：此函数不释放受保护的内存本身（如用户态 RAM），
 * 内存释放由 thread_release 负责。
 */
void mk_task_mem_deinit(mk_task_mem_t *mem)
{
    if (!mem)
    {
        return;
    }

#if IS_ENABLED(CONFIG_MPU)
    for (int i = 0; i < CONFIG_REGION_NUM; i++)
    {
        if (MK_GET_BIT(mem->pt_regions_bit_map[0], i))
        {
            mk_mpu_free_region_slot(mem, i);
        }
    }
#else
    (void)mem;
#endif
}
