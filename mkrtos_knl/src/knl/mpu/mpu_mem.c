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
#include <assert.h>

/* ================================================================
 * 调试开关：设为 1 开启 mpu_mem_alloc 可视化调试输出
 * ================================================================ */
#define MPU_MEM_DEBUG 1

/* ================================================================
 * 核心算法：单 region 覆盖判定
 * ================================================================ */

/* 前置声明（定义在"辅助：waste 计算"节） */
static uint32_t mpu_calc_region_waste(const mpu_cover_region_t *r,
                                       umword_t req_start, umword_t req_end);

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

                /* ---- asserts: region 合法性 ---- */
                assert(is_power_of_2(out->size));
                assert(out->base % out->size == 0);
                assert(out->base <= addr);
                assert(out->base + out->size >= range_end);
                assert(out->srd == 0);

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

                /* ---- asserts: region + sub-region 合法性 ---- */
                assert(is_power_of_2(out->size));
                assert(out->base % out->size == 0);
                assert(out->base <= addr);
                assert(out->base + out->size >= range_end);
                assert(out->size >= 256);
                assert(out->srd <= 0xFF);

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
 * 1. 尝试用 1 个 region 覆盖整个范围（含 sub-region），作为候选
 * 2. 尝试在 2 的幂次对齐边界拆分，递归处理左右子范围
 * 3. 尝试所有可能的 region 分配方式（左 1..N-1, 右 N-左）
 * 4. 从所有候选方案中选取 waste 最小的返回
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
    mpu_cover_region_t best[MPU_COVER_MAX_REGIONS];
    uint32_t best_waste;
    int best_count;

    if (max_regions == 0 || size == 0)
    {
        return -1;
    }

    range_end = addr + size;
    if (range_end < addr) /* 溢出检查 */
    {
        return -1;
    }

    best_count = -1;
    best_waste = 0xFFFFFFFFUL;

    /* ---- 候选 1: 尝试单 region ---- */
    {
        mpu_cover_region_t single;

        if (mpu_try_single(addr, size, &single))
        {
            uint32_t waste = mpu_calc_region_waste(&single, addr, range_end);

            best_waste = waste;
            best_count = 1;
            best[0]   = single;
        }
    }

    /* ---- 候选 2+: 在 2 的幂次边界拆分，递归处理（仅当 max_regions >= 2）---- */
    if (max_regions >= 2)
    {
        umword_t align;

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
                    uint8_t right_n = (uint8_t)(max_regions - left_n);
                    mpu_cover_region_t tmp[MPU_COVER_MAX_REGIONS];
                    int left_cnt, right_cnt;
                    int total;
                    uint32_t total_waste;
                    int k;

                    left_cnt = mpu_decompose_n(addr, left_sz, left_n, tmp);
                    if (left_cnt <= 0)
                    {
                        continue;
                    }

                    right_cnt = mpu_decompose_n(split, right_sz, right_n,
                                                 tmp + left_cnt);
                    if (right_cnt <= 0)
                    {
                        continue;
                    }

                    total = left_cnt + right_cnt;
                    assert((uint8_t)total <= max_regions);

                    /* 计算该分解方案的总 waste（相对于完整请求范围） */
                    total_waste = 0;
                    for (k = 0; k < total; k++)
                    {
                        total_waste += mpu_calc_region_waste(&tmp[k],
                                                              addr, range_end);
                    }

                    /*
                     * 更优方案：waste 更少；
                     * 或 waste 相同但 region 数更少（保留 MPU slot）
                     */
                    if (total_waste < best_waste ||
                        (total_waste == best_waste && total < best_count))
                    {
                        best_waste = total_waste;
                        best_count = total;
                        for (k = 0; k < total; k++)
                        {
                            best[k] = tmp[k];
                        }
                    }
                }
            }
        }
    }

    /* ---- 输出最优方案 ---- */
    if (best_count > 0)
    {
        int k;

        for (k = 0; k < best_count; k++)
        {
            out[k] = best[k];
        }

        /* ---- asserts: 所有 region 合法性 ---- */
        assert((uint8_t)best_count <= max_regions);
        for (k = 0; k < best_count; k++)
        {
            assert(is_power_of_2(out[k].size));
            assert(out[k].base % out[k].size == 0);
            assert(out[k].srd <= 0xFF);
        }
        return best_count;
    }

    return -1;
}

/* ================================================================
 * 辅助：waste 计算
 * ================================================================ */

/**
 * @brief 计算单个 region 的实际保护大小（启用子区域之和）
 *
 * 供 mpu_calc_waste 与调试可视化共同使用，避免重复逻辑。
 *
 * @param r  region 描述
 * @return 实际保护的字节数
 */
static uint32_t mpu_region_protected_size(const mpu_cover_region_t *r)
{
    assert(r != NULL);
    assert(is_power_of_2(r->size));
    assert(r->base % r->size == 0);
    if (r->size >= 256 && r->srd != 0)
    {
        uint32_t sub_sz = (uint32_t)(r->size >> 3);
        int i, cnt = 0;

        for (i = 0; i < 8; i++)
        {
            if (!(r->srd & (1U << i)))
            {
                cnt++;
            }
        }
        return (uint32_t)cnt * sub_sz;
    }
    return (uint32_t)r->size;
}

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
        total_protected += mpu_region_protected_size(&regions[i]);
    }

    if (total_protected > (uint32_t)size)
    {
        return total_protected - (uint32_t)size;
    }
    return 0;
}

/**
 * @brief 计算单个 region 内不在请求 [req_start, req_end) 的 waste 字节
 *
 * 对子区域场景逐 sub-region 判定重叠，部分重叠亦精确计算。
 *
 * @param r         region 描述
 * @param req_start 请求起始地址
 * @param req_end   请求结束地址
 * @return 该 region 内的 waste 字节数
 */
static uint32_t mpu_calc_region_waste(const mpu_cover_region_t *r,
                                       umword_t req_start, umword_t req_end)
{
    umword_t r_end = r->base + r->size;

    assert(r != NULL);
    assert(is_power_of_2(r->size));
    assert(req_end > req_start);

    if (r->size >= 256 && r->srd != 0)
    {
        umword_t sub_sz = r->size >> 3;
        uint32_t waste = 0;
        int i;

        for (i = 0; i < 8; i++)
        {
            umword_t s_start, s_end;
            uint32_t sub_waste = 0;

            if (r->srd & (1U << i))
            {
                continue; /* 禁用 → 不计入 waste */
            }

            s_start = r->base + (umword_t)i * sub_sz;
            s_end   = s_start + sub_sz;

            if (s_end <= req_start || s_start >= req_end)
            {
                sub_waste = (uint32_t)sub_sz;          /* 完全在外 */
            }
            else if (s_start >= req_start && s_end <= req_end)
            {
                sub_waste = 0;                         /* 完全在内 */
            }
            else if (s_start < req_start && s_end > req_end)
            {
                sub_waste = (uint32_t)(sub_sz - (req_end - req_start)); /* 跨越 */
            }
            else if (s_start < req_start)
            {
                sub_waste = (uint32_t)(req_start - s_start); /* 头部 */
            }
            else
            {
                sub_waste = (uint32_t)(s_end - req_end);     /* 尾部 */
            }

            waste += sub_waste;
        }
        return waste;
    }
    else
    {
        /* 整个 region 受保护（无 sub-region 或全部启用） */
        if (r_end <= req_start || r->base >= req_end)
        {
            return (uint32_t)r->size;                    /* 完全在外 */
        }
        {
            uint32_t waste = 0;
            if (r->base < req_start)
            {
                waste += (uint32_t)(req_start - r->base);
            }
            if (r_end > req_end)
            {
                waste += (uint32_t)(r_end - req_end);
            }
            return waste;
        }
    }
}

/* ================================================================
 * 调试可视化输出
 * ================================================================ */

#if MPU_MEM_DEBUG

/**
 * @brief 生成单个 region 的可视化柱状图
 *
 * 8 字符输出。对 size>=256 的 region，每字符对应 1 个 sub-region；
 * 对 size<256 的 region，8 字符均分整个 region。
 *
 * 部分重叠的 sub-region：按重叠超过半数判定为 U，否则 W。
 *
 * 字符含义：
 *   U = 请求范围内被保护（已使用）
 *   W = 保护但未使用（浪费）
 *   D = Sub-region 禁用（无保护）
 *
 * @param[in]  r          region 描述
 * @param[in]  req_start  请求的起始地址
 * @param[in]  req_end    请求的结束地址 (req_start + size)
 * @param[out] buf        输出缓冲区（至少 9 字节）
 */
static void mpu_dump_region_bar(const mpu_cover_region_t *r,
                                 umword_t req_start, umword_t req_end,
                                 char *buf)
{
    umword_t r_end = r->base + r->size;
    int i;

    if (r->size >= 256)
    {
        /* 8 个 sub-region，每个 1 字符 */
        umword_t sub_sz = r->size >> 3;

        for (i = 0; i < 8; i++)
        {
            umword_t s_start = r->base + (umword_t)i * sub_sz;
            umword_t s_end   = s_start + sub_sz;

            if (r->srd & (1U << i))
            {
                buf[i] = 'D'; /* 禁用 */
            }
            else if (s_end <= req_start || s_start >= req_end)
            {
                buf[i] = 'W'; /* 完全在请求外 */
            }
            else if (s_start >= req_start && s_end <= req_end)
            {
                buf[i] = 'U'; /* 完全在请求内 */
            }
            else
            {
                /*
                 * 部分重叠：计算重叠比例，>= 一半标 U，否则 W
                 */
                umword_t overlap_start = (s_start > req_start) ? s_start : req_start;
                umword_t overlap_end   = (s_end < req_end) ? s_end : req_end;
                buf[i] = ((overlap_end - overlap_start) * 2 >= sub_sz) ? 'U' : 'W';
            }
        }
        buf[8] = '\0';
    }
    else
    {
        /*
         * 无 sub-region：8 字符均分整个 region。
         * 计算请求范围在 region 内的起止比例，划出 U / W 分界。
         */
        umword_t clip_start = (req_start > r->base) ? req_start : r->base;
        umword_t clip_end   = (req_end < r_end) ? req_end : r_end;
        uint32_t bytes_per_char;
        int char_start, char_end;

        if (clip_start >= clip_end)
        {
            for (i = 0; i < 8; i++) buf[i] = 'W';
        }
        else
        {
            bytes_per_char = (uint32_t)r->size / 8U;
            if (bytes_per_char == 0) bytes_per_char = 1;

            char_start = (int)((clip_start - r->base) / bytes_per_char);
            char_end   = (int)((clip_end - r->base + bytes_per_char - 1)
                                                       / bytes_per_char);
            if (char_end > 8) char_end = 8;

            for (i = 0; i < char_start; i++)  buf[i] = 'W';
            for (i = char_start; i < char_end; i++) buf[i] = 'U';
            for (i = char_end; i < 8; i++)   buf[i] = 'W';
        }
        buf[8] = '\0';
    }
}

/**
 * @brief 可视化输出 mpu_mem_alloc 的调试信息
 *
 * 输出内容：
 *   - 请求参数（size, max_regions, free_slots）
 *   - 分配结果（ptr, region 数量, waste 总量/百分比）
 *   - 每个 region 的详细信息（base, size, srd, slot, prot, waste）
 *   - 每个 region 的可视化柱状图
 *
 * @param[in] ptr         实际分配的内存地址
 * @param[in] size        请求的大小
 * @param[in] cover       覆盖方案
 * @param[in] max_regions 允许的最大 region 数
 * @param[in] free_slots  空闲 slot 数量
 */
static void mpu_mem_dump_alloc(void *ptr, umword_t size,
                                const mpu_cover_t *cover,
                                uint8_t max_regions, int free_slots)
{
    umword_t req_start = (umword_t)ptr;
    umword_t req_end   = req_start + size;
    uint8_t i;

    printk("\n");
    printk("+================================================+\n");
    printk("|          MPU MEM ALLOC  DEBUG  INFO            |\n");
    printk("+================================================+\n");
    printk("| REQUEST                                        |\n");
    printk("|   size:       %u bytes                         |\n",
           (uint32_t)size);
    printk("|   max_regions: %u                               |\n",
           max_regions);
    printk("|   free_slots:  %d                               |\n",
           free_slots);
    printk("+------------------------------------------------+\n");
    printk("| RESULT                                         |\n");
    printk("|   ptr:       0x%08lx                            |\n",
           (unsigned long)ptr);
    printk("|   regions:   %u                                |\n",
           cover->count);
    printk("|   waste:     %u bytes (%u.%u%%)                  |\n",
           cover->waste,
           size > 0 ? (cover->waste * 100U / (uint32_t)size) : 0U,
           size > 0 ? ((cover->waste * 1000U / (uint32_t)size) % 10U) : 0U);
    printk("+------------------------------------------------+\n");
    printk("| REGION DETAIL                                  |\n");

    for (i = 0; i < cover->count; i++)
    {
        const mpu_cover_region_t *r = &cover->regions[i];
        uint32_t r_prot  = mpu_region_protected_size(r);
        uint32_t r_waste = mpu_calc_region_waste(r, req_start, req_end);
        char bar[9];

        mpu_dump_region_bar(r, req_start, req_end, bar);

        printk("|                                                |\n");
        printk("| R%u: base=0x%08lx sz=%-6u srd=0x%02X          |\n",
               i, (unsigned long)r->base, (uint32_t)r->size, r->srd);
        printk("|     align=%uB  prot=%-5u waste=%-5u            |\n",
               (uint32_t)r->size, r_prot, r_waste);
        printk("|     [%s]  |\n", bar);
    }

    printk("+------------------------------------------------+\n");
    printk("| LEGEND: U=Used  W=Wasted  D=Sub-region disabled|\n");
    printk("+================================================+\n");
    printk("\n");
}

/**
 * @brief 输出空闲块扫描调试信息
 *
 * @param[in] data_addr    空闲块数据区地址
 * @param[in] predict_addr 预测对齐后地址
 * @param[in] size         请求大小
 * @param[in] ret          mpu_decompose 返回值
 */
static void mpu_mem_dump_scan(uint32_t data_addr, umword_t predict_addr,
                               umword_t size, int ret)
{
    printk("[MPU SCAN] free_data=0x%08lx predict=0x%08lx "
           "size=%u decompose_ret=%d\n",
           (unsigned long)data_addr, (unsigned long)predict_addr,
           (uint32_t)size, ret);
}

#endif /* MPU_MEM_DEBUG */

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
        uint8_t k;

        out->count = ret;
        out->waste = mpu_calc_waste(out->regions, (uint8_t)ret, size);

        /* ---- asserts: 所有 region 覆盖 [addr, addr+size) ---- */
        assert((uint8_t)ret <= max_regions);
        for (k = 0; k < (uint8_t)ret; k++)
        {
            const mpu_cover_region_t *r = &out->regions[k];
            assert(is_power_of_2(r->size));
            assert(r->base % r->size == 0);
            assert(r->srd <= 0xFF);
            /* region 必须与请求范围有交集 */
            assert(r->base + r->size > addr);
            assert(r->base < addr + size);
            /* region 不溢出 */
            assert(r->base + r->size > r->base);
        }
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

    assert(mem != NULL);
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

    assert(mem != NULL);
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
#if MPU_MEM_DEBUG
            mpu_mem_dump_scan(data_addr, predict_addr, (umword_t)size, ret);
#endif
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

            /* ---- asserts: 分配后基础检查 ---- */
            assert((umword_t)ptr % 32 == 0);
            assert((umword_t)ptr + (umword_t)size > (umword_t)ptr);

            {
                mpu_cover_t actual_cover;
                int ret2;

                ret2 = mpu_decompose((umword_t)ptr, (umword_t)size,
                                     max_regions, &actual_cover);
#if MPU_MEM_DEBUG
                /*
                 * data_addr 指向原始空闲块，predict=ptr 是实际分配地址。
                 * 可对比预测地址与实际地址是否一致。
                 */
                mpu_mem_dump_scan(data_addr, (umword_t)ptr,
                                   (umword_t)size, ret2);
#endif
                if (ret2 <= 0 || (uint8_t)ret2 > max_regions)
                {
                    /* 实际地址与预测不符，释放并尝试下一块 */
                    kmem_free_align(ptr);
                    heap_iter = next_iter;
                    continue;
                }
                cover = actual_cover;

                /* ---- asserts: 覆盖方案验证 ---- */
                assert(cover.count > 0 && cover.count <= max_regions);
                {
                    uint8_t ck;
                    for (ck = 0; ck < cover.count; ck++)
                    {
                        const mpu_cover_region_t *cr = &cover.regions[ck];
                        assert(is_power_of_2(cr->size));
                        assert(cr->base % cr->size == 0);
                        assert(cr->srd <= 0xFF);
                        /* 请求的 [ptr, ptr+size) 与该 region 有交集 */
                        assert(cr->base + cr->size > (umword_t)ptr);
                        assert(cr->base < (umword_t)ptr + (umword_t)size);
                        /* region 不溢出 */
                        assert(cr->base + cr->size > cr->base);
                    }
                }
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

    /* ---- asserts: 最终完整性校验 ---- */
    assert(ptr != NULL);
    assert((umword_t)ptr % 32 == 0);
    assert(*count_out > 0 && *count_out <= max_regions);
    {
        uint8_t ck;
        for (ck = 0; ck < *count_out; ck++)
        {
            /* region_info_t 与 mpu_cover_region_t 一致性 */
            assert(regions_out[ck].start_addr == (umword_t)ptr);
            assert(regions_out[ck].size == (umword_t)size);
            assert(is_power_of_2(regions_out[ck].block_size));
            assert(regions_out[ck].block_start_addr % regions_out[ck].block_size == 0);
            assert(regions_out[ck].slot < CONFIG_REGION_NUM);
        }
    }

#if MPU_MEM_DEBUG
    mpu_mem_dump_alloc(ptr, (umword_t)size, &cover, max_regions, free_slots);
#endif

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

    /* ---- asserts: 释放参数合法性 ---- */
    assert(count <= CONFIG_REGION_NUM);
    if (count > 0)
    {
        assert(regions != NULL);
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

    /* ---- asserts: decompose 结果合法性 ---- */
    assert(cover.count > 0 && cover.count <= max_regions);
    assert(addr + (umword_t)size > addr); /* 无溢出 */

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

    /* ---- asserts: 最终 region_info 合法性 ---- */
    {
        uint8_t ck;
        for (ck = 0; ck < *count_out; ck++)
        {
            assert(regions_out[ck].start_addr == addr);
            assert(regions_out[ck].size == (umword_t)size);
            assert(is_power_of_2(regions_out[ck].block_size));
            assert(regions_out[ck].block_start_addr % regions_out[ck].block_size == 0);
            assert(regions_out[ck].slot < CONFIG_REGION_NUM);
        }
    }

    return 0;
}
