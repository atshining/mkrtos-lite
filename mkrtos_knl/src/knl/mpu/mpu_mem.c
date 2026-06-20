/**
 * @file mpu_mem.c
 * @author ATShining (1358745329@qq.com)
 * @brief MPU 感知内存分配算法（简化版）
 *
 * 在满足 ARMv7-M MPU region 约束（2的幂次大小、基地址对齐到大小）
 * 的前提下，从内核堆中分配内存并用 MPU region 完整保护。
 *
 * 核心算法：递归二分拆分
 * - 基准情况：尝试用 1 个 region（含 sub-region）覆盖整个范围
 * - N>=2：在 2 的幂次对齐边界拆分，左右各分配若干 region
 * - 支持任意 region 数量 N（理论上任意范围最多需 3 个 region）
 *
 * @version 1.0
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <types.h>
#include <util.h>
#include <err.h>
#include <kmem.h>
#include <mm_chain.h>
#include <task.h>
#include <task_mem.h>
#include <mpu_mem.h>
#include <asm/mpu.h>
#include <string.h>
#include <printk.h>

/* ================================================================
 * 核心算法：单 region 覆盖判定
 * ================================================================ */

/**
 * @brief 尝试用一个 MPU region 覆盖 [addr, addr+size)
 *
 * 遍历所有可行的 region 大小 R（从最小可能值的 2 的幂次开始，
 * 逐次翻倍），找到第一个可行方案：
 * - R < 256: 无 sub-region 功能，必须精确对齐（addr == ALIGN_DOWN(addr, R)）
 * - R >= 256: 利用 sub-region 裁剪，只需保证启用子区域覆盖 [addr, addr+size)
 *
 * @param[in]  addr  保护起始地址
 * @param[in]  size  保护范围大小（字节）
 * @param[out] out   成功时写入 region 参数
 * @return TRUE 成功, FALSE 失败
 */
static bool_t mpu_try_single(umword_t addr, umword_t size,
                             mpu_cover_region_t *out)
{
    umword_t min_pow2;
    umword_t range_end;
    umword_t R;

    if (size == 0)
    {
        return FALSE;
    }

    range_end = addr + size;
    /* 溢出检查 */
    if (range_end < addr)
    {
        return FALSE;
    }

    /* 最小 region 大小 = max(32, 向上对齐到 2 的幂次) */
    min_pow2 = align_power_of_2(size);
    if (min_pow2 < 32)
    {
        min_pow2 = 32;
    }

    for (R = min_pow2; R != 0; R <<= 1)
    {
        umword_t base = ALIGN_DOWN(addr, R);

        /* region 必须能延伸到 range_end */
        if (base + R < range_end)
        {
            continue;
        }

        if (R < 256)
        {
            /* 无 sub-region: 必须严格对齐 */
            if (addr == base)
            {
                out->base = base;
                out->size = R;
                out->srd  = 0;
                return TRUE;
            }
            continue;
        }

        /* R >= 256: sub-region 可用 */
        {
            umword_t sub_sz = R >> 3; /* R / 8 */
            uint32_t first, last;

            first = (uint32_t)((addr - base) / sub_sz);
            last  = (uint32_t)((range_end - 1 - base) / sub_sz);

            if (first > last || last >= 8)
            {
                continue;
            }

            /* 验证启用 [first, last] 完全覆盖 [addr, addr+size) */
            if (base + first * sub_sz <= addr &&
                base + (last + 1) * sub_sz >= range_end)
            {
                uint32_t sr_count = last - first + 1;
                uint32_t enabled_mask;

                enabled_mask = ((1UL << sr_count) - 1) << first;
                out->base = base;
                out->size = R;
                out->srd  = (uint8_t)((~enabled_mask) & 0xFF);
                return TRUE;
            }
        }
    }

    return FALSE;
}

/* ================================================================
 * 核心算法：递归二分拆分
 * ================================================================ */

/**
 * @brief 递归将地址范围分解为 MPU region 集合
 *
 * 算法：
 * 1. 基准情况：尝试用 1 个 region 覆盖整个范围（含 sub-region）
 * 2. 否则在 2 的幂次对齐边界拆分，递归处理左右子范围
 * 3. 尝试所有可能的 region 分配方式（左 1..N-1, 右 N-左）
 *
 * 确定性：对齐遍历顺序固定（32→2GB），region 分配从少到多，
 * 相同输入始终返回相同输出（幂等）。
 *
 * @param[in]  addr         保护起始地址
 * @param[in]  size         保护范围大小
 * @param[in]  max_regions  可用的最大 region 数
 * @param[out] out          成功时写入 region 数组
 * @return 使用的 region 数（>0），失败返回 -1
 */
static int mpu_decompose_n(umword_t addr, umword_t size,
                           uint8_t max_regions, mpu_cover_region_t *out)
{
    umword_t range_end;
    umword_t align;

    if (max_regions == 0 || size == 0)
    {
        return -1;
    }

    range_end = addr + size;
    if (range_end < addr) /* 溢出检查 */
    {
        return -1;
    }

    /* ---- 基准情况：尝试单 region ---- */
    if (mpu_try_single(addr, size, &out[0]))
    {
        return 1;
    }

    if (max_regions == 1)
    {
        return -1;
    }

    /* ---- 在 2 的幂次边界拆分，递归处理 ---- */
    for (align = 32; align != 0; align <<= 1)
    {
        umword_t split = ALIGN(addr, align);
        umword_t left_sz, right_sz;

        if (split <= addr || split >= range_end)
        {
            continue;
        }

        left_sz  = split - addr;
        right_sz = range_end - split;

        /* 尝试所有 region 分配方式 */
        {
            uint8_t left_n;

            for (left_n = 1; left_n < max_regions; left_n++)
            {
                uint8_t right_n = max_regions - left_n;
                int left_cnt, right_cnt;

                left_cnt = mpu_decompose_n(addr, left_sz, left_n, out);
                if (left_cnt <= 0)
                {
                    continue;
                }

                right_cnt = mpu_decompose_n(split, right_sz, right_n,
                                             out + left_cnt);
                if (right_cnt > 0)
                {
                    return left_cnt + right_cnt;
                }
            }
        }
    }

    return -1;
}

/* ================================================================
 * 辅助：waste 计算
 * ================================================================ */

/**
 * @brief 计算覆盖方案的 waste（保护但未使用的字节数）
 *
 * @param regions  region 数组
 * @param count    region 数量
 * @param size     请求的字节数
 * @return waste 字节数
 */
static uint32_t mpu_calc_waste(const mpu_cover_region_t *regions,
                                uint8_t count, umword_t size)
{
    uint32_t total_protected = 0;
    uint8_t i;

    for (i = 0; i < count; i++)
    {
        const mpu_cover_region_t *r = &regions[i];

        if (r->size < 256 || r->srd == 0)
        {
            /* 无 sub-region 或全部启用: 整个 region 受保护 */
            total_protected += (uint32_t)r->size;
        }
        else
        {
            /* 从 srd 位图计数启用的子区域 */
            uint32_t sub_sz = (uint32_t)(r->size >> 3);
            int s, sr_cnt = 0;

            for (s = 0; s < 8; s++)
            {
                if (!(r->srd & (1U << s)))
                {
                    sr_cnt++;
                }
            }
            total_protected += (uint32_t)sr_cnt * sub_sz;
        }
    }

    if (total_protected > (uint32_t)size)
    {
        return total_protected - (uint32_t)size;
    }
    return 0;
}

/* ================================================================
 * 公共接口：mpu_decompose
 * ================================================================ */

/**
 * @brief 纯函数：将地址范围分解为 MPU region 集合
 *
 * 不做内存分配或硬件操作，仅做算法计算。适用于测试和离线分析。
 *
 * @param[in]  addr         保护起始地址
 * @param[in]  size         保护范围大小
 * @param[in]  max_regions  可用的最大 region 数
 * @param[out] out          成功时写入覆盖方案
 * @return 使用的 region 数（>0），失败返回 -1
 */
int mpu_decompose(umword_t addr, umword_t size,
                  uint8_t max_regions, mpu_cover_t *out)
{
    int ret;

    if (!out)
    {
        return -1;
    }

    ret = mpu_decompose_n(addr, size, max_regions, out->regions);
    if (ret > 0)
    {
        out->count = ret;
        out->waste = mpu_calc_waste(out->regions, (uint8_t)ret, size);
    }
    return ret;
}

/* ================================================================
 * Region Slot 管理
 *
 * 注意: 以下函数操作 pt_regions_bit_map 无内部锁保护。
 * 调用者需确保在单线程上下文（如任务创建）中使用，
 * 或自行提供外部同步。
 * ================================================================ */

/**
 * @brief 从任务位图分配一个空闲 region slot
 *
 * @param[in] mem 任务内存结构
 * @return slot 索引 (0 ~ CONFIG_REGION_NUM-1)，失败返回 -1
 */
int mpu_alloc_region_slot(task_mem_t *mem)
{
    int i;

    for (i = 0; i < CONFIG_REGION_NUM; i++)
    {
        if (!MK_GET_BIT(mem->pt_regions_bit_map[0], i))
        {
            MK_SET_BIT(mem->pt_regions_bit_map[0], i);
            return i;
        }
    }
    return -1;
}

/**
 * @brief 释放 region slot 回位图
 */
void mpu_free_region_slot(task_mem_t *mem, int slot)
{
    if (slot >= 0 && slot < CONFIG_REGION_NUM)
    {
        MK_CLR_BIT(mem->pt_regions_bit_map[0], slot);
        mpu_region_clr(slot); /* 已内置 MPU disable/enable 保护 */
        memset(&mem->pt_regions[slot], 0, sizeof(region_info_t));
    }
}

/**
 * @brief 统计空闲 region slot 数量
 */
int mpu_count_free_slots(task_mem_t *mem)
{
    int i, count = 0;

    for (i = 0; i < CONFIG_REGION_NUM; i++)
    {
        if (!MK_GET_BIT(mem->pt_regions_bit_map[0], i))
        {
            count++;
        }
    }
    return count;
}

/* ================================================================
 * 公共接口：mpu_mem_alloc
 * ================================================================ */

/**
 * @brief MPU 感知的内存分配
 *
 * 从内核堆中分配 size 字节连续内存，用最多 max_regions 个 MPU region
 * 完整保护。采用首适配策略，遍历空闲块找到第一个可被 MPU 覆盖的位置。
 *
 * @param[in]  task         所属任务（region slot 从此任务分配）
 * @param[in]  size         请求字节数（内部向上对齐到 4）
 * @param[in]  attrs        MPU 访问权限（REGION_RWX 等）
 * @param[out] regions_out  成功时填入 region_info_t 数组，
 *                          调用者需保证至少有 max_regions 个元素的空间
 * @param[out] count_out    实际使用的 region 数量
 * @param[in]  max_regions  允许消耗的最大 region 数
 * @return 已保护内存指针，失败返回 NULL
 */
void *mpu_mem_alloc(struct task *task, size_t size, uint8_t attrs,
                    region_info_t *regions_out, uint8_t *count_out,
                    uint8_t max_regions)
{
    mpu_cover_t cover;
    void *ptr;
    int free_slots;
    uint8_t i;

    /* ---- 参数校验 ---- */
    if (!task || size == 0 || max_regions == 0 || !regions_out || !count_out)
    {
        return NULL;
    }

    size = ALIGN(size, 4);

    /* 检查可用 region slot */
    free_slots = mpu_count_free_slots(&task->mem);
    if (free_slots <= 0)
    {
        return NULL;
    }
    if (max_regions > (uint8_t)free_slots)
    {
        max_regions = (uint8_t)free_slots;
    }

    /* ---- 遍历空闲块，找到 MPU 可覆盖的分配位置 ---- */
    {
        struct mem_heap *heap_iter = NULL;

        while (1)
        {
            struct mem_heap *next_iter = NULL;
            uint32_t data_addr;
            umword_t predict_addr;
            int ret;

            heap_iter = kmem_get_free_next(heap_iter, (int32_t)size,
                                           &data_addr, &next_iter);
            if (!heap_iter)
            {
                return NULL;
            }

            /*
             * 预测 kmem_alloc_align(size, 32) 从此空闲块返回的地址：
             * mem_alloc_align 会对 data_addr 做 32 对齐，结果即
             * ALIGN(data_addr, 32)。若对齐后仍在此块范围内，
             * 且 MPU 可覆盖，则该块为候选。
             */
            predict_addr = ALIGN((umword_t)data_addr, 32);
            if (predict_addr + size > (umword_t)data_addr + heap_iter->size)
            {
                heap_iter = next_iter;
                continue;
            }

            ret = mpu_decompose(predict_addr, (umword_t)size,
                                max_regions, &cover);
            if (ret <= 0)
            {
                heap_iter = next_iter;
                continue;
            }

            /* 候选块通过预测，实际分配并 TOCTOU 验证 */
            ptr = kmem_alloc_align((size_t)size, 32);
            if (!ptr)
            {
                return NULL;
            }

            {
                mpu_cover_t actual_cover;
                int ret2;

                ret2 = mpu_decompose((umword_t)ptr, (umword_t)size,
                                     max_regions, &actual_cover);
                if (ret2 <= 0 || (uint8_t)ret2 > max_regions)
                {
                    /* 实际地址与预测不符，释放并尝试下一块 */
                    kmem_free_align(ptr);
                    heap_iter = next_iter;
                    continue;
                }
                cover = actual_cover;
            }
            break;
        }
    }

    /* ---- 分配 region slots 并计算寄存器值 ---- */
    for (i = 0; i < cover.count; i++)
    {
        int slot;
        region_info_t *ri;

        slot = mpu_alloc_region_slot(&task->mem);
        if (slot < 0)
        {
            /* 回退已分配的 slots */
            uint8_t j;
            for (j = 0; j < i; j++)
            {
                int prev_slot = (int)regions_out[j].slot;
                mpu_free_region_slot(&task->mem, prev_slot);
            }
            kmem_free_align(ptr);
            return NULL;
        }

        ri = &task->mem.pt_regions[slot];

        mpu_calc_regs(ri,
                      cover.regions[i].base,
                      cover.regions[i].size,
                      attrs,
                      (uint8_t)slot,
                      cover.regions[i].srd);

        ri->start_addr       = (umword_t)ptr;
        ri->size             = (umword_t)size;
        ri->block_start_addr = cover.regions[i].base;
        ri->block_size       = cover.regions[i].size;
        ri->region           = cover.regions[i].srd; /* SRD 子区域禁止位图 */
        ri->slot             = (uint8_t)slot;        /* region 槽位索引 */

        /* 输出（暂存到输出数组，用于批量写入硬件） */
        regions_out[i] = *ri;
    }

    /* ---- 批量写入硬件 MPU regions（一次禁用/使能）---- */
    mpu_region_set_batch(regions_out, cover.count);

    *count_out = cover.count;
    return ptr;
}

/**
 * @brief 释放 mpu_mem_alloc 分配的内存
 *
 * @param[in] task     所属任务
 * @param[in] ptr      之前返回的内存指针
 * @param[in] regions  mpu_mem_alloc 填入的 region_info_t 数组
 * @param[in] count    region 数量
 */
void mpu_mem_free(struct task *task, void *ptr,
                  region_info_t *regions, uint8_t count)
{
    uint8_t i;

    if (!task || !ptr)
    {
        return;
    }

    /* 释放 MPU region slots */
    for (i = 0; i < count; i++)
    {
        int slot = (int)regions[i].slot;

        if (slot >= 0 && slot < CONFIG_REGION_NUM)
        {
            mpu_free_region_slot(&task->mem, slot);
        }
    }

    /* 释放堆内存 */
    kmem_free_align(ptr);
}

/**
 * @brief 对已有地址范围设置 MPU 保护（不分配内存）
 *
 * 用于保护 flash 上的 text/rodata 等只读区域。
 * 调用 mpu_decompose 分解地址范围 → 分配 region slot →
 * 计算寄存器值 → 批量写入硬件。
 *
 * 与 mpu_mem_alloc 的区别：不调用 kmem_alloc_align，
 * 仅对传入的已有地址范围建立 MPU region。
 */
int mpu_region_protect(struct task *task, umword_t addr, size_t size,
                        uint8_t attrs, region_info_t *regions_out,
                        uint8_t *count_out, uint8_t max_regions)
{
    mpu_cover_t cover;
    int ret;
    uint8_t i;
    int free_slots;

    if (!task || size == 0 || max_regions == 0 || !regions_out || !count_out)
        return -1;

    free_slots = mpu_count_free_slots(&task->mem);
    if (free_slots <= 0)
        return -1;
    if (max_regions > (uint8_t)free_slots)
        max_regions = (uint8_t)free_slots;

    ret = mpu_decompose(addr, (umword_t)size, max_regions, &cover);
    if (ret <= 0 || (uint8_t)ret > max_regions)
        return -1;

    for (i = 0; i < cover.count; i++)
    {
        int slot;
        region_info_t *ri;

        slot = mpu_alloc_region_slot(&task->mem);
        if (slot < 0)
        {
            uint8_t j;
            for (j = 0; j < i; j++)
            {
                int prev_slot = (int)regions_out[j].slot;
                mpu_free_region_slot(&task->mem, prev_slot);
            }
            return -1;
        }

        ri = &task->mem.pt_regions[slot];

        mpu_calc_regs(ri,
                      cover.regions[i].base,
                      cover.regions[i].size,
                      attrs,
                      (uint8_t)slot,
                      cover.regions[i].srd);

        ri->start_addr       = addr;
        ri->size             = (umword_t)size;
        ri->block_start_addr = cover.regions[i].base;
        ri->block_size       = cover.regions[i].size;
        ri->region           = cover.regions[i].srd;
        ri->slot             = (uint8_t)slot;

        regions_out[i] = *ri;
    }

    mpu_region_set_batch(regions_out, cover.count);

    *count_out = cover.count;
    return 0;
}
