/**
 * @file mpu_mem.c
 * @author ATShining (1358745329@qq.com)
 * @brief MPU 感知内存分配算法
 *
 * 在满足 ARMv7-M MPU region 约束（2的幂次大小、基地址对齐到大小）
 * 的前提下，从内核堆中分配内存并用 MPU region 完整保护。
 *
 * 核心优化：
 * - 充分利用 sub-region 功能，允许一个 region 裁剪保护范围，
 *   将原本需要 2 个 region 的场景压缩为 1 个 region。
 * - 通过预扫描空闲块并评分，选择 region 消耗最少 + waste 最小的方案。
 *
 * @version 0.1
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
 * 内部类型定义
 * ================================================================ */

/** 候选分配方案（内部使用） */
typedef struct mpu_candidate
{
    umword_t    alloc_addr;  /* 建议的分配地址 */
    uint32_t    alloc_size;  /* 需要分配的总大小 */
    mpu_cover_t cover;       /* MPU region 分解方案 */
} mpu_candidate_t;

/* ================================================================
 * 核心算法：单 region 覆盖判定
 * ================================================================ */

/**
 * @brief 尝试用一个 MPU region 覆盖 [addr, addr+size)
 *
 * 遍历所有可行的 region 大小 R（从最小可能值的 2 的幂次开始，
 * 逐次翻倍），找到第一个可行方案：
 *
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
            uint32_t enabled_mask;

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
 * 核心算法：范围分解
 * ================================================================ */

/**
 * @brief 将地址范围 [addr, addr+size) 分解为 MPU region 集合
 *
 * 三阶段策略：
 * 1. 尝试单 region 覆盖（含 sub-region 优化）
 * 2. 在 2 的幂次边界处拆分，尝试双 region 覆盖
 * 3. 贪心回退 — 每次从当前位置取最大可覆盖块
 *
 * @param[in]  addr         保护起始地址
 * @param[in]  size         保护范围大小
 * @param[in]  max_regions  可用的最大 region 数
 * @param[out] out          成功时写入覆盖方案
 * @return 使用的 region 数（>0），失败返回 -1
 */
static int mpu_decompose_impl(umword_t addr, umword_t size,
                              uint8_t max_regions, mpu_cover_t *out)
{
    umword_t range_end;

    /* 参数检查 */
    if (size == 0 || max_regions == 0)
    {
        return -1;
    }

    range_end = addr + size;
    if (range_end < addr) /* 溢出 */
    {
        return -1;
    }

    /* ---- 阶段 1: 单 region ---- */
    if (mpu_try_single(addr, size, &out->regions[0]))
    {
        out->count = 1;
        return 1;
    }

    /* ---- 阶段 2: 双 region 拆分 ---- */
    if (max_regions >= 2)
    {
        /*
         * 策略 A: 在 2 的幂次边界处拆分。
         * 从 32B 到 2GB 尝试所有可能的对齐边界。
         */
        static const umword_t split_aligns[] = {
            32, 64, 128, 256, 512, 1024, 2048, 4096,
            8192, 16384, 32768, 65536, 131072, 262144,
            524288, 1048576, 2097152, 4194304, 8388608,
            16777216, 33554432, 67108864, 134217728,
            268435456, 536870912, 1073741824, 2147483648
        };
        int i;

        for (i = 0; i < (int)ARRARY_LEN(split_aligns); i++)
        {
            umword_t split = ALIGN(addr, split_aligns[i]);
            umword_t left_sz, right_sz;

            if (split <= addr || split >= range_end)
            {
                continue;
            }

            left_sz  = split - addr;
            right_sz = range_end - split;

            if (mpu_try_single(addr, left_sz, &out->regions[0]) &&
                mpu_try_single(split, right_sz, &out->regions[1]))
            {
                out->count = 2;
                return 2;
            }
        }

        /*
         * 策略 B: 在中点附近按最大 2 的幂次对齐拆分。
         * 补充策略 A 可能遗漏的 case（例如中点恰好不是 2 的幂次边界）。
         */
        {
            umword_t mid_align = align_power_of_2(size >> 1);
            if (mid_align >= 32)
            {
                umword_t split = ALIGN(addr, mid_align);
                if (split > addr && split < range_end)
                {
                    umword_t left_sz  = split - addr;
                    umword_t right_sz = range_end - split;

                    if (mpu_try_single(addr, left_sz, &out->regions[0]) &&
                        mpu_try_single(split, right_sz, &out->regions[1]))
                    {
                        out->count = 2;
                        return 2;
                    }
                }
            }
        }
    }

    /* ---- 阶段 3: 贪心覆盖 ---- */
    if (max_regions >= 2)
    {
        umword_t cursor = addr;
        uint8_t  count  = 0;

        while (cursor < range_end && count < max_regions)
        {
            umword_t remaining = range_end - cursor;
            umword_t R;
            bool_t   found = FALSE;

            /* 从大到小尝试 region 大小 */
            for (R = align_power_of_2(remaining); R >= 32; R >>= 1)
            {
                umword_t base       = ALIGN_DOWN(cursor, R);
                umword_t region_end = base + R;
                uint8_t  srd_val    = 0;
                umword_t covered;

                if (region_end <= cursor)
                {
                    continue;
                }

                if (R < 256)
                {
                    /* 无 sub-region: 必须精确对齐 */
                    if (cursor != base)
                    {
                        continue;
                    }
                    covered = MIN(R, remaining);
                }
                else
                {
                    umword_t sub_sz = R >> 3;
                    uint32_t first, last;

                    first = (uint32_t)((cursor - base) / sub_sz);
                    last  = (uint32_t)((range_end - 1 - base) / sub_sz);

                    if (first > last || last >= 8)
                    {
                        continue;
                    }
                    if (base + first * sub_sz > cursor)
                    {
                        continue;
                    }

                    {
                        uint32_t sr_cnt  = last - first + 1;
                        uint32_t enabled = ((1UL << sr_cnt) - 1) << first;
                        srd_val = (uint8_t)((~enabled) & 0xFF);
                    }
                    covered = base + (last + 1) * sub_sz - cursor;
                }

                if (covered == 0)
                {
                    continue;
                }

                out->regions[count].base = base;
                out->regions[count].size = R;
                out->regions[count].srd  = srd_val;
                count++;
                cursor += covered;
                found = TRUE;
                break;
            }

            if (!found)
            {
                return -1; /* 无法覆盖 */
            }
        }

        if (cursor >= range_end)
        {
            out->count = count;
            return count;
        }
    }

    return -1; /* 无法覆盖 */
}

/* ================================================================
 * 候选方案评分与比较
 * ================================================================ */

/**
 * @brief 计算覆盖方案的实际 waste
 *
 * waste = 启用的子区域总字节数 - 请求的实际字节数。
 * 对于 sub-region region（R >= 256），从 srd 位图直接计数启用的子区域。
 */
static uint32_t mpu_cover_calc_waste(const mpu_cover_t *cover,
                                     umword_t addr, umword_t size)
{
    uint32_t total_waste = 0;
    umword_t cursor = addr;
    umword_t range_end = addr + size;
    uint8_t i;

    for (i = 0; i < cover->count && cursor < range_end; i++)
    {
        const mpu_cover_region_t *r = &cover->regions[i];
        uint32_t protected_bytes;

        if (r->size < 256 || r->srd == 0)
        {
            /* 无 sub-region 或全部启用: 整个 region 受保护 */
            protected_bytes = (uint32_t)r->size;
        }
        else
        {
            /* 从 srd 位图直接计数启用的子区域 */
            uint32_t sub_sz = (uint32_t)(r->size >> 3);
            int s, sr_cnt = 0;

            for (s = 0; s < 8; s++)
            {
                if (!(r->srd & (1U << s)))
                {
                    sr_cnt++;
                }
            }
            protected_bytes = (uint32_t)sr_cnt * sub_sz;
        }

        /* 此 region 覆盖范围内的实际请求字节数 */
        {
            umword_t region_end   = r->base + r->size;
            umword_t overlap_start = MAX(cursor, r->base);
            umword_t overlap_end   = MIN(range_end, region_end);
            umword_t overlap_size  = (overlap_end > overlap_start)
                                     ? (overlap_end - overlap_start) : 0;

            if (protected_bytes > overlap_size)
            {
                total_waste += protected_bytes - (uint32_t)overlap_size;
            }
        }

        cursor = r->base + r->size;
        if (cursor > range_end)
        {
            cursor = range_end;
        }
    }

    return total_waste;
}

/**
 * @brief 比较两个候选方案，返回 TRUE 表示 a 优于 b
 *
 * 优先级: region 数量 > waste > 分配地址（越小越好）
 */
static bool_t mpu_candidate_better(const mpu_candidate_t *a,
                                 const mpu_candidate_t *b)
{
    if (a == NULL) return FALSE;
    if (b == NULL) return TRUE;

    if (a->cover.count != b->cover.count)
    {
        return a->cover.count < b->cover.count;
    }
    if (a->cover.waste != b->cover.waste)
    {
        return a->cover.waste < b->cover.waste;
    }
    /* 地址靠前有助于减少碎片 */
    return a->alloc_addr < b->alloc_addr;
}

/* ================================================================
 * 空闲块搜索
 * ================================================================ */

/**
 * @brief 在空闲块中搜索最佳 MPU 分配位置
 *
 * @param[in]  size         请求大小
 * @param[in]  max_regions  最大可用 region 数
 * @param[out] best         最佳候选方案
 * @return TRUE 找到可行方案
 */
static bool_t mpu_search_free_blocks(umword_t size, uint8_t max_regions,
                                   mpu_candidate_t *best)
{
    struct mem_heap *heap = NULL;
    uint32_t data_addr;
    bool_t found = FALSE;

    memset(best, 0, sizeof(*best));

    /*
     * 使用 kmem_get_free_next 安全迭代器:
     * out_next 在持锁状态下读取，避免 TOCTOU 竞争。
     */
    {
        struct mem_heap *next_iter = NULL;

        while (1)
        {
            struct mem_heap *next_out = NULL;

            heap = kmem_get_free_next(next_iter, (int32_t)size,
                                      &data_addr, &next_out);
            if (!heap)
            {
                break;
            }

            {
                umword_t block_data_end;
                umword_t try_addr;
                uint32_t offset;
                /*
                 * 搜索偏移策略：从 data_addr 开始，按 2 的幂次对齐递增，
                 * 避免全量 O(n) 搜索。
                 */
                static const uint32_t try_offsets[] = {
                    0, 32, 64, 128, 256, 512, 1024, 2048, 4096
                };

                /*
                 * 注意: heap->size 在锁内读取，锁释放后可能被修改。
                 * 我们仅将其作为启发式边界，实际分配时仍要验证。
                 */
                block_data_end = data_addr + heap->size;

                for (offset = 0;
                     offset < ARRARY_LEN(try_offsets);
                     offset++)
                {
                    mpu_cover_t cover;
                    int ret;

                    try_addr = ALIGN(data_addr, try_offsets[offset]);
                    if (try_addr < data_addr)
                    {
                        try_addr = data_addr;
                    }
                    if (try_addr + size > block_data_end)
                    {
                        break;
                    }

                    ret = mpu_decompose_impl((umword_t)try_addr, size,
                                             max_regions, &cover);
                    if (ret > 0)
                    {
                        mpu_candidate_t cand;

                        cand.alloc_addr = try_addr;
                        cand.alloc_size = size;
                        cand.cover      = cover;
                        cand.cover.waste = mpu_cover_calc_waste(
                            &cover, try_addr, size);

                        if (!found || mpu_candidate_better(&cand, best))
                        {
                            *best = cand;
                            found = TRUE;

                            /* 完美方案（1 region, 0 waste），提前退出 */
                            if (cover.count == 1 && cand.cover.waste == 0)
                            {
                                return TRUE;
                            }
                        }
                    }
                }
            }

            /* 使用持锁状态下安全读取的 next 指针继续迭代 */
            next_iter = next_out;
        }
    }

    return found;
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
 * 公共接口
 * ================================================================ */

/**
 * @brief MPU 感知的内存分配
 *
 * 从内核堆中分配 size 字节连续内存，用最多 max_regions 个 MPU region
 * 完整保护。算法自动选择最优空闲块位置，并利用 sub-region 功能减少
 * region 消耗和内存浪费。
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
    mpu_candidate_t best;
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

    /* ---- 搜索最佳空闲块位置 ---- */
    if (!mpu_search_free_blocks((umword_t)size, max_regions, &best))
    {
        return NULL;
    }

    /* ---- 实际分配内存 ---- */
    {
        /*
         * 使用最小 MPU 对齐 (32B) 而非 region size 对齐。
         * region size 可能非常大（如 32KB），若作为 mem_alloc_align
         * 的 align 参数，内部会临时分配 align 对齐后的大块
         * （如 32KB），在内存紧张时极其浪费且危险。
         *
         * MPU sub-region 允许 region base 远低于分配地址，
         * 所以只需确保分配地址满足最小 32B 对齐即可。
         * 具体地址由 TOCTOU 检查验证 MPU 覆盖可行性。
         */
        best.alloc_size = (uint32_t)size;

        ptr = kmem_alloc_align(best.alloc_size, 32);
        if (!ptr)
        {
            return NULL;
        }
    }

    /*
     * 用实际分配地址重新计算 MPU 覆盖方案。
     * 这同时是 TOCTOU 安全检查和地址适配：
     * 搜索阶段基于启发式地址，实际分配地址可能不同，
     * 但 MPU sub-region 有足够灵活性适配新地址。
     */
    {
        mpu_cover_t actual_cover;
        int ret;

        ret = mpu_decompose_impl((umword_t)ptr, (umword_t)size,
                                 max_regions, &actual_cover);
        if (ret <= 0 || (uint8_t)ret > max_regions)
        {
            kmem_free_align(ptr);
            return NULL;
        }
        best.cover = actual_cover;
    }

    /* ---- 重新计算 waste ---- */
    best.cover.waste = mpu_cover_calc_waste(&best.cover,
                                            (umword_t)ptr, (umword_t)size);

    /* ---- 分配 region slots 并计算寄存器值 ---- */
    for (i = 0; i < best.cover.count; i++)
    {
        int slot;
        region_info_t *ri;

        slot = mpu_alloc_region_slot(&task->mem);
        if (slot < 0)
        {
            /* 理论上不应该发生（已经预先检查），回退 */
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
                      best.cover.regions[i].base,
                      best.cover.regions[i].size,
                      attrs,
                      (uint8_t)slot,
                      best.cover.regions[i].srd);

        ri->start_addr       = (umword_t)ptr;
        ri->size             = (umword_t)size;
        ri->block_start_addr = best.cover.regions[i].base;
        ri->block_size       = best.cover.regions[i].size;
        ri->region           = best.cover.regions[i].srd; /* SRD 子区域禁止位图 */
        ri->slot             = (uint8_t)slot;             /* region 槽位索引 */

        /* 输出（暂存到输出数组，用于批量写入硬件） */
        regions_out[i] = *ri;
    }

    /* ---- 批量写入硬件 MPU regions（一次禁用/使能）---- */
    mpu_region_set_batch(regions_out, best.cover.count);

    *count_out = best.cover.count;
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

    /* 释放堆内存（使用 free_align 兼容对齐分配的隐藏指针路径） */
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

/**
 * @brief 纯函数：将地址范围分解为 MPU region 集合
 *
 * 不做内存分配或硬件操作，仅做算法计算。适用于测试和离线分析。
 *
 * @param[in]  addr         保护起始地址
 * @param[in]  size         保护范围大小
 * @param[in]  max_regions  可用的最大 region 数
 * @param[out] out          成功时写入覆盖方案（含每个 region 的 base/size/srd）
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

    ret = mpu_decompose_impl(addr, size, max_regions, out);
    if (ret > 0)
    {
        out->waste = mpu_cover_calc_waste(out, addr, size);
    }
    return ret;
}
