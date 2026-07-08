/**
 * @file mpu_mem.c
 * @author ATShining (1358745329@qq.com)
 * @brief MPU 感知内存分配算法
 *
 * 在满足 ARMv7-M MPU region 约束（2的幂次大小、基地址对齐到大小）
 * 的前提下，从内核堆中分配内存并用 MPU region 完整保护。
 *
 * 核心算法：递归二分拆分 + 全局 waste 最小化
 * - 穷举单 region 与多 region 拆分方案，选取 waste 最小的
 * - 所有递归层级使用原始完整请求范围评判 waste（非子范围）
 * - region 数量上限 = CONFIG_REGION_NUM（默认 8）
 * - 分配侧使用 sub-region 粒度对齐以最小化 waste
 *
 * @version 2.0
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
 * 调试开关：设为 1 开启 mk_mpu_mem_alloc 可视化调试输出
 * ================================================================ */
/* ARMv7-M 调试输出（展示 SRD、power-of-2 region），v8 无此概念故关闭 */
#if CONFIG_MPU_VERSION < 2
#define MPU_MEM_DEBUG 1
#else
#define MPU_MEM_DEBUG 0
#endif

/* ================================================================
 * 算法常量
 * ================================================================ */

/* 递归分解最大深度。
 * 理论最坏情况：每层拆分将地址范围二分，从 4GB 空间压缩至 32B
 * 最小 region，约需 log2(4G/32) ≈ 27 层。实践中 max_regions 限制
 * 使拆分次数 ≤ max_regions-1，远低于此值。取 CONFIG_REGION_NUM 覆盖
 * 所有合理场景。
 */
#define MPU_DECOMPOSE_MAX_DEPTH CONFIG_REGION_NUM

/* 编译期守卫：确保 mk_mpu_cover_t 容量不小于理论最小要求 */
_Static_assert(MK_MPU_COVER_MAX_REGIONS >= 3,
               "MK_MPU_COVER_MAX_REGIONS must be >= 3 (theoretical min for any range)");

/*
 * 静态存储：替代 mpu_decompose_n 栈上的 best[] 和 tmp[] 大数组。
 *
 * 每个递归深度需要独立的 best（最优候选缓存）和 tmp（子递归输出）。
 * 最大深度 = MPU_DECOMPOSE_MAX_DEPTH = CONFIG_REGION_NUM（默认 8），
 * 共节省约 192 字节/层 × 8 层 ≈ 1.5 KB 内核栈空间。
 *
 * 线程安全：mpu_decompose_n 仅在单线程上下文（task 创建/exec）
 * 中调用，且递归是深度优先的，同一深度仅有一个活跃调用。
 */
#if CONFIG_MPU_VERSION < 2
/* ---- 以下为 ARMv7-M 专用：2的幂次分解 + SRD 子区域算法 ---- */
static mk_mpu_cover_region_t decomp_best[MPU_DECOMPOSE_MAX_DEPTH + 1][MK_MPU_COVER_MAX_REGIONS];
static mk_mpu_cover_region_t decomp_tmp[MPU_DECOMPOSE_MAX_DEPTH + 1][MK_MPU_COVER_MAX_REGIONS];

/* ================================================================
 * 核心算法：单 region 覆盖判定
 * ================================================================ */

/* 前置声明（定义在"辅助：waste 计算"节） */
static uint32_t mpu_calc_region_waste(const mk_mpu_cover_region_t *r,
                                       umword_t req_start, umword_t req_end);

/**
 * @brief 尝试用一个 MPU region 覆盖 [addr, addr+size)
 *
 * 遍历所有可行的 region 大小 R，从 min_pow2（max(32, 对齐到 2 的幂次)）
 * 开始逐次翻倍，返回**第一个**可行方案：
 * - R < 256: 无 sub-region 功能，必须精确对齐（addr == ALIGN_DOWN(addr, R)）
 * - R >= 256: 利用 sub-region 裁剪，启用覆盖 [addr, addr+size) 的最小子区域集
 *
 * 设计决策 —— "首次可行即返回"：
 * 较小的 R 意味着更少的 sub-region 粒度浪费，因此第一个可行方案
 * （即最小可行的 R）自然是最优单 region 方案。无需遍历更大的 R。
 *
 * @param[in]  addr  保护起始地址
 * @param[in]  size  保护范围大小（字节）
 * @param[out] out   成功时写入 region 参数
 * @return TRUE 成功, FALSE 失败
 */
static bool_t mpu_try_single(umword_t addr, umword_t size,
                             mk_mpu_cover_region_t *out)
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
 * 1. 尝试用 1 个 region 覆盖当前子范围，作为候选
 * 2. 尝试在 2 的幂次对齐边界拆分，递归处理左右子范围
 * 3. 尝试所有可能的 region 分配方式（左 1..N-1, 右 N-左）
 * 4. 从所有候选方案中选取 waste 最小的返回
 *
 * 确定性：对齐遍历顺序固定（32→2GB），region 分配从少到多，
 * 相同输入始终返回相同输出（幂等）。
 *
 * 关键设计：所有 waste 计算均相对于**原始完整请求范围** (orig_addr,
 * orig_range_end)，而非当前子范围。这确保：
 * - 左侧 region 伸入右侧空间时，重叠部分视为覆盖请求（非 waste）
 * - 递归的每一层评判标准一致，不会因子范围视角差异丢弃更优方案
 *
 * 复杂度与提前退出：
 * - 单 region 候选 waste=0 时立即返回（无法更优）
 * - 拆分候选 waste=0 时跳过剩余分配方式
 * - 最坏情况：max_regions × log2(4GB/32) 次递归调用，实际远低于此值
 *
 * @param[in]  addr            当前子范围起始地址
 * @param[in]  size            当前子范围大小
 * @param[in]  max_regions     可用的最大 region 数（须 ≤ MK_MPU_COVER_MAX_REGIONS）
 * @param[in]  depth           当前递归深度（用于防止栈溢出，调用者传 0）
 * @param[in]  orig_addr       原始完整请求起始地址（用于 waste 计算）
 * @param[in]  orig_range_end  原始完整请求结束地址（用于 waste 计算）
 * @param[out] out             成功时写入 region 数组
 * @return 使用的 region 数（>0），失败返回 -1
 */
static int mpu_decompose_n(umword_t addr, umword_t size,
                           uint8_t max_regions, uint8_t depth,
                           umword_t orig_addr, umword_t orig_range_end,
                           mk_mpu_cover_region_t *out)
{
    umword_t range_end;
    mk_mpu_cover_region_t * const best = decomp_best[depth];
    uint32_t best_waste;
    int best_count;

    if (max_regions == 0 || size == 0)
    {
        return -1;
    }

    /* 深度保护：防止理论上的无限递归导致栈溢出 */
    if (depth > MPU_DECOMPOSE_MAX_DEPTH)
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
        mk_mpu_cover_region_t single;

        if (mpu_try_single(addr, size, &single))
        {
            /*
             * waste 相对于原始完整请求范围计算，而非当前子范围。
             * 这确保 region 伸入相邻子范围时不会被误判为浪费。
             */
            uint32_t waste = mpu_calc_region_waste(&single, orig_addr,
                                                    orig_range_end);

            best_waste = waste;
            best_count = 1;
            best[0]   = single;

            /* 提前退出：waste=0 已是理论最优，无需尝试拆分 */
            if (waste == 0)
            {
                out[0] = best[0];
                return 1;
            }
        }
    }

    /* ---- 候选 2+: 在 2 的幂次边界拆分，递归处理（仅当 max_regions >= 2）---- */
    if (max_regions >= 2 && best_waste > 0)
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
                    mk_mpu_cover_region_t * const tmp = decomp_tmp[depth];
                    int left_cnt, right_cnt;
                    int total;
                    uint32_t total_waste;
                    int k;

                    /*
                     * 递归调用始终传递原始请求范围 (orig_addr, orig_range_end)，
                     * 确保子递归也用完整范围评判方案优劣。
                     */
                    left_cnt = mpu_decompose_n(addr, left_sz, left_n,
                                                (uint8_t)(depth + 1),
                                                orig_addr, orig_range_end, tmp);
                    if (left_cnt <= 0)
                    {
                        continue;
                    }

                    right_cnt = mpu_decompose_n(split, right_sz, right_n,
                                                 (uint8_t)(depth + 1),
                                                 orig_addr, orig_range_end,
                                                 tmp + left_cnt);
                    if (right_cnt <= 0)
                    {
                        continue;
                    }

                    total = left_cnt + right_cnt;
                    /* 守卫：理论保证 total ≤ MK_MPU_COVER_MAX_REGIONS */
                    assert(total <= MK_MPU_COVER_MAX_REGIONS);
                    assert((uint8_t)total <= max_regions);

                    /*
                     * 所有 region 的 waste 均相对于原始完整请求范围，
                     * 而非当前子范围。子递归已用相同标准评判，此处为
                     * 最终一致性校验。
                     */
                    total_waste = 0;
                    for (k = 0; k < total; k++)
                    {
                        total_waste += mpu_calc_region_waste(&tmp[k],
                                                              orig_addr,
                                                              orig_range_end);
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

                        /* 提前退出：waste=0 已是理论最优 */
                        if (best_waste == 0)
                        {
                            goto output_best;
                        }
                    }
                }
            }
        }
    }

output_best:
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
static uint32_t mpu_region_protected_size(const mk_mpu_cover_region_t *r)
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
static uint32_t mpu_calc_waste(const mk_mpu_cover_region_t *regions,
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
static uint32_t mpu_calc_region_waste(const mk_mpu_cover_region_t *r,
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
static void mpu_dump_region_bar(const mk_mpu_cover_region_t *r,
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
 * @brief 可视化输出 mk_mpu_mem_alloc 的调试信息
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
                                const mk_mpu_cover_t *cover,
                                uint8_t max_regions, int free_slots)
{
    umword_t req_start = (umword_t)ptr;
    umword_t req_end   = req_start + size;
    uint8_t i;

    mk_printk_direct("\n");
    mk_printk_direct("+================================================+\n");
    mk_printk_direct("|          MPU MEM ALLOC  DEBUG  INFO            |\n");
    mk_printk_direct("+================================================+\n");
    mk_printk_direct("| REQUEST                                        |\n");
    mk_printk_direct("|   size:       %u bytes                         |\n",
           (uint32_t)size);
    mk_printk_direct("|   max_regions: %u                               |\n",
           max_regions);
    mk_printk_direct("|   free_slots:  %d                               |\n",
           free_slots);
    mk_printk_direct("+------------------------------------------------+\n");
    mk_printk_direct("| RESULT                                         |\n");
    mk_printk_direct("|   ptr:       0x%08lx                            |\n",
           (unsigned long)ptr);
    mk_printk_direct("|   regions:   %u                                |\n",
           cover->count);
    mk_printk_direct("|   waste:     %u bytes (%u.%u%%)                  |\n",
           cover->waste,
           size > 0 ? (cover->waste * 100U / (uint32_t)size) : 0U,
           size > 0 ? ((cover->waste * 1000U / (uint32_t)size) % 10U) : 0U);
    mk_printk_direct("+------------------------------------------------+\n");
    mk_printk_direct("| REGION DETAIL                                  |\n");

    for (i = 0; i < cover->count; i++)
    {
        const mk_mpu_cover_region_t *r = &cover->regions[i];
        uint32_t r_prot  = mpu_region_protected_size(r);
        uint32_t r_waste = mpu_calc_region_waste(r, req_start, req_end);
        char bar[9];

        mpu_dump_region_bar(r, req_start, req_end, bar);

        mk_printk_direct("|                                                |\n");
        mk_printk_direct("| R%u: base=0x%08lx sz=%-6u srd=0x%02X          |\n",
               i, (unsigned long)r->base, (uint32_t)r->size, r->srd);
        mk_printk_direct("|     align=%uB  prot=%-5u waste=%-5u            |\n",
               (uint32_t)r->size, r_prot, r_waste);
        mk_printk_direct("|     [%s]  |\n", bar);
    }

    mk_printk_direct("+------------------------------------------------+\n");
    mk_printk_direct("| LEGEND: U=Used  W=Wasted  D=Sub-region disabled|\n");
    mk_printk_direct("+================================================+\n");
    mk_printk_direct("\n");
}

/**
 * @brief 输出空闲块扫描调试信息
 *
 * @param[in] data_addr    空闲块数据区地址
 * @param[in] predict_addr 预测对齐后地址
 * @param[in] size         请求大小
 * @param[in] ret          mk_mpu_decompose 返回值
 */
static void mpu_mem_dump_scan(uint32_t data_addr, umword_t predict_addr,
                               umword_t size, int ret)
{
    mk_printk_direct("[MPU SCAN] free_data=0x%08lx predict=0x%08lx "
           "size=%u decompose_ret=%d\n",
           (unsigned long)data_addr, (unsigned long)predict_addr,
           (uint32_t)size, ret);
}

#endif /* MPU_MEM_DEBUG */
#endif /* CONFIG_MPU_VERSION < 2 */

/* ================================================================
 * 公共接口：mk_mpu_decompose
 * ================================================================ */

/**
 * @brief 纯函数：将地址范围分解为 MPU region 集合
 *
 * 不做内存分配或硬件操作，仅做算法计算。适用于测试和离线分析。
 *
 * @param[in]  addr         保护起始地址
 * @param[in]  size         保护范围大小
 * @param[in]  max_regions  可用的最大 region 数（内部钳位到 MK_MPU_COVER_MAX_REGIONS）
 * @param[out] out          成功时写入覆盖方案
 * @return 使用的 region 数（>0），失败返回 -1
 */
int mk_mpu_decompose(umword_t addr, umword_t size,
                  uint8_t max_regions, mk_mpu_cover_t *out)
{
    int ret;

    if (!out)
    {
        return -1;
    }

    /* 钳位：防御性编程，防止调用者传入超过输出数组容量的值 */
    if (max_regions > MK_MPU_COVER_MAX_REGIONS)
    {
        max_regions = MK_MPU_COVER_MAX_REGIONS;
    }

#if CONFIG_MPU_VERSION >= 2
    /*
     * ARMv8-M：region 为 [base, limit]，粒度 32B，无 2 的幂次约束、无 SRD。
     * 一段连续内存恒为单个 region：base 向下 32B 对齐，end 向上 32B 对齐。
     * 绝不能走 ARMv7-M 的 SRD 分解（v8 无子区域，被 SRD 禁用的部分会变成
     * 可访问，造成越权）。
     */
    {
        umword_t base = addr & ~((umword_t)MPU_ALIGN_SIZE - 1U);
        umword_t end  = ALIGN(addr + size, (umword_t)MPU_ALIGN_SIZE);

        (void)max_regions; /* v8 单 region 恒足够 */
        out->count            = 1;
        out->regions[0].base  = base;
        out->regions[0].size  = end - base;
        out->regions[0].srd   = 0;
        out->waste            = (uint32_t)((end - base) - size);
        return 1;
    }
#else
    ret = mpu_decompose_n(addr, size, max_regions, 0,
                          addr, addr + size, out->regions);
    if (ret > 0)
    {
        uint8_t k;

        out->count = ret;
        out->waste = mpu_calc_waste(out->regions, (uint8_t)ret, size);

        /* ---- asserts: 所有 region 覆盖 [addr, addr+size) ---- */
        assert((uint8_t)ret <= max_regions);
        assert((uint8_t)ret <= MK_MPU_COVER_MAX_REGIONS);
        for (k = 0; k < (uint8_t)ret; k++)
        {
            const mk_mpu_cover_region_t *r = &out->regions[k];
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
#endif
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
int mk_mpu_alloc_region_slot(mk_task_mem_t *mem)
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
void mk_mpu_free_region_slot(mk_task_mem_t *mem, int slot)
{
    if (slot >= 0 && slot < CONFIG_REGION_NUM)
    {
        MK_CLR_BIT(mem->pt_regions_bit_map[0], slot);
        mpu_region_clr(slot); /* 已内置 MPU disable/enable 保护 */
        memset(&mem->pt_regions[slot], 0, sizeof(mk_region_info_t));
    }
}

/**
 * @brief 统计空闲 region slot 数量
 */
int mk_mpu_count_free_slots(mk_task_mem_t *mem)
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
 * 公共接口：mk_mpu_mem_alloc
 * ================================================================ */

/**
 * @brief MPU 感知的内存分配
 *
 * 从内核堆中分配 size 字节连续内存，用最多 max_regions 个 MPU region
 * 完整保护。采用最小化 waste 策略：扫描所有空闲块，选取 MPU 覆盖后
 * waste 最小的位置。
 *
 * 对齐策略：首选 sub-region 粒度对齐（最小区间的 1/8），可大幅降低
 * waste；若不成功则回退到 32 字节对齐。
 *
 * @param[in]  task         所属任务（region slot 从此任务分配）
 * @param[in]  size         请求字节数（内部向上对齐到 4）
 * @param[in]  attrs        MPU 访问权限（REGION_RWX 等）
 * @param[out] regions_out  成功时填入 mk_region_info_t 数组，
 *                          调用者需保证至少有 max_regions 个元素的空间
 * @param[out] count_out    实际使用的 region 数量
 * @param[in]  max_regions  允许消耗的最大 region 数
 * @return 已保护内存指针，失败返回 NULL
 */
void *mk_mpu_mem_alloc(struct mk_task *task, size_t size, uint8_t attrs,
                    mk_region_info_t *regions_out, uint8_t *count_out,
                    uint8_t max_regions)
{
    mk_mpu_cover_t cover;
    void *ptr = NULL;
    int free_slots;
    uint8_t i;

    /* ---- 参数校验 ---- */
    if (!task || size == 0 || max_regions == 0 || !regions_out || !count_out)
    {
        return NULL;
    }

    size = ALIGN(size, 4);

    /* 检查可用 region slot */
    free_slots = mk_mpu_count_free_slots(&task->mem);
    if (free_slots <= 0)
    {
        return NULL;
    }
    if (max_regions > (uint8_t)free_slots)
    {
        max_regions = (uint8_t)free_slots;
    }

#if CONFIG_MPU_VERSION >= 2
    /*
     * ARMv8-M 简化路径：一段连续内存恒为单个 region（base/limit 模型，
     * 32B 粒度，无 2 幂次约束、无 SRD）。直接申请 32B 对齐内存，
     * 用 1 个 region 保护即可，无需堆扫描与 waste 最小化。
     */
    {
        int slot;
        mk_region_info_t *ri;
        umword_t base, limit;

        ptr = mk_kmem_alloc_align(size, (size_t)MPU_ALIGN_SIZE);
        if (!ptr)
        {
            return NULL;
        }

        slot = mk_mpu_alloc_region_slot(&task->mem);
        if (slot < 0)
        {
            mk_kmem_free_align(ptr);
            return NULL;
        }

        ri = &task->mem.pt_regions[slot];

        base  = (umword_t)ptr;
        limit = ALIGN(base + (umword_t)size, (umword_t)MPU_ALIGN_SIZE) - 1U;

        mpu_calc_regs(ri, base, limit - base + 1U, attrs, (uint8_t)slot, 0);

        ri->start_addr       = (umword_t)ptr;
        ri->size             = (umword_t)size;
        ri->block_start_addr = base;
        ri->block_size       = limit - base + 1U;
        ri->region           = 0;
        ri->slot             = (uint8_t)slot;

        mpu_region_set(slot, ri->rbar, ri->rlar);

        regions_out[0] = *ri;
        *count_out = 1;

        return ptr;
    }
#else /* CONFIG_MPU_VERSION < 2 — ARMv7-M 堆扫描 + waste 最小化 */
    /*
     * 扫描空闲块 → 靶向分配 → MPU 覆盖验证。
     *
     * 策略：遍历空闲块，每个块以 2 的幂次 offset 步进
     * （0, 32, 64, 128, 256, ...），尝试不同的 predict_addr
     * = data_addr + offset。选取 waste 最小的 (块, offset) 组合，
     * 通过 mk_kmem_alloc_from_block_offset_locked 精确分配。
     *
     * 为什么用 offset 而非 ALIGN(data, align)：
     * 当 data_addr 高度对齐时（如 0x20000000），ALIGN(data, any_align)
     * 恒等于 data_addr，所有位置退化同一个。而 offset 步进显式地
     * 移动 predict_addr，打破对齐退化，使多 region 分解的拆分点
     * 得以暴露。
     *
     * 扫描与分配在持锁状态下原子完成。
     */
    {
        struct mk_mem_heap *heap_iter = NULL;
        uint32_t best_waste = 0xFFFFFFFFUL;
        mk_mpu_cover_t best_cover;
        uint32_t best_data_addr = 0;
        umword_t best_predict_addr = 0;
        uint32_t best_offset = 0;
        uint32_t min_alloc_size;
        int found = 0;

        /*
         * min_alloc_size: offset=0 时的最小需求，
         * 用作 hope_size 过滤块。更大 offset 需要更多空间，
         * 在内层循环中单独校验。
         */
        min_alloc_size = (uint32_t)ALIGN((umword_t)size + sizeof(size_t), 4);

        /* ---- 持锁：扫描 → 分配（原子操作）---- */
        mk_kmem_lock();

        /* ---- 扫描：遍历所有空闲块，每块以 offset 步进 ---- */
        while (1)
        {
            struct mk_mem_heap *next_iter = NULL;
            uint32_t data_addr, blk_size;
            umword_t offset;

            heap_iter = mk_kmem_get_free_next_locked(heap_iter,
                                (int32_t)min_alloc_size,
                                &data_addr, &blk_size, &next_iter);
            if (!heap_iter)
            {
                break;
            }

            /*
             * 对当前块，以 2 的幂次 offset 步进尝试不同位置。
             * offset = 0, 32, 64, 128, 256, 512, ...
             */
            for (offset = 0;
                 offset + (umword_t)size <= blk_size;
                 offset = (offset == 0) ? 32 : (offset << 1))
            {
                umword_t predict_addr;
                int ret;

                predict_addr = (umword_t)data_addr + offset;

                /*
                 * offset > 0 时分配器需切出前缀，要求额外空间。
                 * offset == 0 时只需 min_alloc_size。
                 */
                if (offset > 0)
                {
                    if (offset < MK_MEM_HEAP_STRUCT_SIZE ||
                        blk_size < offset + min_alloc_size)
                    {
                        continue;
                    }
                }

                ret = mk_mpu_decompose(predict_addr, (umword_t)size,
                                    max_regions, &cover);
#if MPU_MEM_DEBUG
                mpu_mem_dump_scan(data_addr, predict_addr, (umword_t)size, ret);
#endif
                if (ret <= 0)
                {
                    continue;
                }

                if (cover.waste < best_waste)
                {
                    best_waste       = cover.waste;
                    best_cover       = cover;
                    best_data_addr   = data_addr;
                    best_predict_addr = predict_addr;
                    best_offset      = (uint32_t)offset;
                    found            = 1;

                    if (best_waste == 0)
                    {
                        goto allocate;
                    }
                }
            }
            heap_iter = next_iter;
        }

        if (!found)
        {
            mk_kmem_unlock();
            return NULL;
        }

    allocate:
        /*
         * ---- 从最优块以最优 offset 精确分配 ----
         *
         * mk_kmem_alloc_from_block_offset_locked 在 data_addr+offset
         * 处切分块，释放前缀，返回 predict_addr。
         */
        ptr = mk_kmem_alloc_from_block_offset_locked(best_data_addr,
                                                      (size_t)size,
                                                      best_offset);

        /* ---- 解锁（分配完成）---- */
        mk_kmem_unlock();

        if (!ptr)
        {
            return NULL;
        }

        /* ---- asserts: 分配后基础检查 ---- */
        assert((umword_t)ptr + (umword_t)size > (umword_t)ptr);
        /* ptr == best_predict_addr: offset 分配保证地址一致性 */
        assert((umword_t)ptr == best_predict_addr);
        /* 注：ptr 不保证 32 字节对齐，MPU 通过 sub-region 处理 */

        /*
         * 防御性 TOCTOU 验证 + 一致性断言。
         * 由于 ptr == best_predict_addr，结果必须匹配 best_cover。
         */
        {
            mk_mpu_cover_t actual_cover;
            int ret2;

            ret2 = mk_mpu_decompose((umword_t)ptr, (umword_t)size,
                                 max_regions, &actual_cover);
#if MPU_MEM_DEBUG
            mpu_mem_dump_scan(0, (umword_t)ptr, (umword_t)size, ret2);
#endif
            if (ret2 <= 0 || (uint8_t)ret2 > max_regions)
            {
                mk_kmem_free_align(ptr);
                return NULL;
            }
            cover = actual_cover;

            assert(cover.count == best_cover.count);
            assert(cover.waste == best_cover.waste);
            assert(cover.count > 0 && cover.count <= max_regions);
            {
                uint8_t ck;
                for (ck = 0; ck < cover.count; ck++)
                {
                    const mk_mpu_cover_region_t *cr = &cover.regions[ck];
#if CONFIG_MPU_VERSION < 2
                    assert(is_power_of_2(cr->size));
                    assert(cr->base % cr->size == 0);
#else
                    assert((cr->size % MPU_ALIGN_SIZE) == 0);
                    assert((cr->base % MPU_ALIGN_SIZE) == 0);
#endif
                    assert(cr->srd <= 0xFF);
                    assert(cr->base + cr->size > (umword_t)ptr);
                    assert(cr->base < (umword_t)ptr + (umword_t)size);
                    assert(cr->base + cr->size > cr->base);
                }
            }
        }
    }

    /* ---- 分配 region slots 并计算寄存器值 ---- */
    for (i = 0; i < cover.count; i++)
    {
        int slot;
        mk_region_info_t *ri;

        slot = mk_mpu_alloc_region_slot(&task->mem);
        if (slot < 0)
        {
            /* 回退已分配的 slots */
            uint8_t j;
            for (j = 0; j < i; j++)
            {
                int prev_slot = (int)regions_out[j].slot;
                mk_mpu_free_region_slot(&task->mem, prev_slot);
            }
            mk_kmem_free_align(ptr);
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
        ri->region           = cover.regions[i].srd; /* ARMv7-M SRD；v8 不使用 */
        ri->slot             = (uint8_t)slot;        /* region 槽位索引 */

        /* 输出（暂存到输出数组，用于批量写入硬件） */
        regions_out[i] = *ri;
    }

    /* ---- 批量写入硬件 MPU regions（一次禁用/使能）---- */
    mpu_region_set_batch(regions_out, cover.count);

    *count_out = cover.count;

    /* ---- asserts: 最终完整性校验 ---- */
    assert(ptr != NULL);
    assert(*count_out > 0 && *count_out <= max_regions);
    {
        uint8_t ck;
        for (ck = 0; ck < *count_out; ck++)
        {
            /* mk_region_info_t 与 mk_mpu_cover_region_t 一致性 */
            if (regions_out[ck].start_addr != (umword_t)ptr)
            {
                mk_printk_direct("mk_mpu_mem_alloc: region[%u/%u] start_addr mismatch: "
                       "0x%lx != 0x%lx (size=0x%lx, block_base=0x%lx, "
                       "block_size=0x%lx, slot=%u)\n",
                       ck, *count_out,
                       (unsigned long)regions_out[ck].start_addr,
                       (unsigned long)ptr,
                       (unsigned long)regions_out[ck].size,
                       (unsigned long)regions_out[ck].block_start_addr,
                       (unsigned long)regions_out[ck].block_size,
                       regions_out[ck].slot);
            }
            assert(regions_out[ck].start_addr == (umword_t)ptr);
            assert(regions_out[ck].size == (umword_t)size);
#if CONFIG_MPU_VERSION < 2
            assert(is_power_of_2(regions_out[ck].block_size));
            assert(regions_out[ck].block_start_addr % regions_out[ck].block_size == 0);
#else
            /* ARMv8-M: block_size 为 32B 倍数(非2幂次)，base 仅需 32B 对齐 */
            assert((regions_out[ck].block_size % MPU_ALIGN_SIZE) == 0);
            assert((regions_out[ck].block_start_addr % MPU_ALIGN_SIZE) == 0);
#endif
            assert(regions_out[ck].slot < CONFIG_REGION_NUM);
        }
    }

#if MPU_MEM_DEBUG
    mpu_mem_dump_alloc(ptr, (umword_t)size, &cover, max_regions, free_slots);
#endif

    return ptr;
#endif /* CONFIG_MPU_VERSION < 2 — ARMv7-M 堆扫描路径结束 */
}

/**
 * @brief 释放 mk_mpu_mem_alloc 分配的内存
 *
 * @param[in] task     所属任务
 * @param[in] ptr      之前返回的内存指针
 * @param[in] regions  mk_mpu_mem_alloc 填入的 mk_region_info_t 数组
 * @param[in] count    region 数量
 */
void mk_mpu_mem_free(struct mk_task *task, void *ptr,
                  mk_region_info_t *regions, uint8_t count)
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
            mk_mpu_free_region_slot(&task->mem, slot);
        }
    }

    /* 释放堆内存 */
    mk_kmem_free_align(ptr);
}

/**
 * @brief 对已有地址范围设置 MPU 保护（不分配内存）
 *
 * 用于保护 flash 上的 text/rodata 等只读区域。
 * 调用 mk_mpu_decompose 分解地址范围 → 分配 region slot →
 * 计算寄存器值 → 批量写入硬件。
 *
 * 与 mk_mpu_mem_alloc 的区别：不调用 mk_kmem_alloc_align，
 * 仅对传入的已有地址范围建立 MPU region。
 */
int mk_mpu_region_protect(struct mk_task *task, umword_t addr, size_t size,
                        uint8_t attrs, mk_region_info_t *regions_out,
                        uint8_t *count_out, uint8_t max_regions)
{
    mk_mpu_cover_t cover;
    int ret;
    uint8_t i;
    int free_slots;

    if (!task || size == 0 || max_regions == 0 || !regions_out || !count_out)
        return -1;

    free_slots = mk_mpu_count_free_slots(&task->mem);
    if (free_slots <= 0)
        return -1;
    if (max_regions > (uint8_t)free_slots)
        max_regions = (uint8_t)free_slots;

    ret = mk_mpu_decompose(addr, (umword_t)size, max_regions, &cover);
    if (ret <= 0 || (uint8_t)ret > max_regions)
        return -1;

    /* ---- asserts: decompose 结果合法性 ---- */
    assert(cover.count > 0 && cover.count <= max_regions);
    assert(addr + (umword_t)size > addr); /* 无溢出 */

    for (i = 0; i < cover.count; i++)
    {
        int slot;
        mk_region_info_t *ri;

        slot = mk_mpu_alloc_region_slot(&task->mem);
        if (slot < 0)
        {
            uint8_t j;
            for (j = 0; j < i; j++)
            {
                int prev_slot = (int)regions_out[j].slot;
                mk_mpu_free_region_slot(&task->mem, prev_slot);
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

    /* ---- asserts: 最终 mk_region_info 合法性 ---- */
    {
        uint8_t ck;
        for (ck = 0; ck < *count_out; ck++)
        {
            /*
             * 在断言前显式检查并输出调试信息，帮助定位 mk_mpu_region_protect
             * 中 region 数据不一致的根因（例如栈溢出或 cover.count 异常）。
             */
            if (regions_out[ck].start_addr != addr)
            {
                mk_printk_direct("mk_mpu_region_protect: region[%u/%u] start_addr mismatch: "
                       "0x%lx != 0x%lx (size=0x%lx, block_base=0x%lx, "
                       "block_size=0x%lx, slot=%u)\n",
                       ck, *count_out,
                       (unsigned long)regions_out[ck].start_addr,
                       (unsigned long)addr,
                       (unsigned long)regions_out[ck].size,
                       (unsigned long)regions_out[ck].block_start_addr,
                       (unsigned long)regions_out[ck].block_size,
                       regions_out[ck].slot);
            }
            assert(regions_out[ck].start_addr == addr);
            assert(regions_out[ck].size == (umword_t)size);
#if CONFIG_MPU_VERSION < 2
            assert(is_power_of_2(regions_out[ck].block_size));
            assert(regions_out[ck].block_start_addr % regions_out[ck].block_size == 0);
#else
            assert((regions_out[ck].block_size % MPU_ALIGN_SIZE) == 0);
            assert((regions_out[ck].block_start_addr % MPU_ALIGN_SIZE) == 0);
#endif
            assert(regions_out[ck].slot < CONFIG_REGION_NUM);
        }
    }

    return 0;
}
