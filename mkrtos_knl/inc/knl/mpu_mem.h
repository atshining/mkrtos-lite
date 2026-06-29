/**
 * @file mpu_mem.h
 * @author ATShining (1358745329@qq.com)
 * @brief MPU 感知内存分配公共接口
 *
 * 在 ARMv7-M MPU region 约束（2 的幂次大小、基地址对齐）下，
 * 从内核堆分配内存并用 MPU 完整保护。自动利用 sub-region 功能
 * 减少 region 消耗。
 *
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

#include <types.h>
#include <task_mem.h>

struct mk_task;

/* ================================================================
 * 公开类型
 * ================================================================ */

/** 单个 MPU region 的覆盖描述 */
typedef struct mk_mpu_cover_region
{
    umword_t base;  /* region 基地址（对齐到 size） */
    umword_t size;  /* region 大小（2 的幂次） */
    uint8_t srd;    /* sub-region disable bits（0 = 全部子区域启用） */
} mk_mpu_cover_region_t;

/**
 * 单次分解可使用的最大 region 数。
 *
 * 理论上任意地址范围最多 3 个 region 即可完整覆盖，但更多 region
 * 可能进一步降低 waste。此处取硬件 region 总数作为上限，允许调用者
 * 用更多的 region 换取更低的内存浪费。
 */
#define MK_MPU_COVER_MAX_REGIONS CONFIG_REGION_NUM

/** 完整 MPU 覆盖方案 */
typedef struct mk_mpu_cover
{
    mk_mpu_cover_region_t regions[MK_MPU_COVER_MAX_REGIONS];
    uint8_t  count;  /* 实际使用的 region 数 */
    uint32_t waste;  /* 保护但未使用的总字节数 */
} mk_mpu_cover_t;

/* ================================================================
 * 公共接口
 * ================================================================ */

/**
 * @brief MPU 感知的内存分配
 *
 * 从内核堆中分配 size 字节连续内存，并用最多 max_regions 个 MPU region
 * 完整保护。算法自动选择最优空闲块位置，利用 sub-region 功能减少
 * region 消耗和内存浪费。
 *
 * @param[in]  task         所属任务
 * @param[in]  size         请求字节数（内部向上对齐到 4）
 * @param[in]  attrs        MPU 访问权限（REGION_RWX 等）
 * @param[out] regions_out  成功时填入占用的 mk_region_info_t
 * @param[out] count_out    成功时返回实际使用的 region 数
 * @param[in]  max_regions  允许消耗的最大 region 数
 * @return 已保护内存指针，失败返回 NULL
 */
void *mk_mpu_mem_alloc(struct mk_task *task, size_t size, uint8_t attrs,
                    mk_region_info_t *regions_out, uint8_t *count_out,
                    uint8_t max_regions);

/**
 * @brief 释放 mk_mpu_mem_alloc 分配的内存
 *
 * 释放堆内存并回收占用的 MPU region slots。
 *
 * @param[in] task     所属任务
 * @param[in] ptr      之前返回的内存指针
 * @param[in] regions  mk_mpu_mem_alloc 填入的 mk_region_info_t 数组
 * @param[in] count    region 数量
 */
void mk_mpu_mem_free(struct mk_task *task, void *ptr,
                  mk_region_info_t *regions, uint8_t count);

/**
 * @brief 对已有地址范围设置 MPU 保护（不分配内存）
 *
 * @param[in]  task         所属任务
 * @param[in]  addr         受保护地址范围起始地址
 * @param[in]  size         受保护范围大小（字节）
 * @param[in]  attrs        MPU 访问权限（REGION_RO 等）
 * @param[out] regions_out  成功时填入占用的 mk_region_info_t
 * @param[out] count_out    成功时返回实际使用的 region 数
 * @param[in]  max_regions  允许消耗的最大 region 数
 * @return 0 成功，-1 失败
 */
int mk_mpu_region_protect(struct mk_task *task, umword_t addr, size_t size,
                        uint8_t attrs, mk_region_info_t *regions_out,
                        uint8_t *count_out, uint8_t max_regions);

/**
 * @brief 纯函数：将地址范围分解为 MPU region 集合
 *
 * 不做内存分配或硬件操作，仅做算法计算。适用于测试和离线分析。
 *
 * @param[in]  addr         保护起始地址
 * @param[in]  size         保护范围大小（字节）
 * @param[in]  max_regions  可用的最大 region 数
 * @param[out] out          成功时写入覆盖方案
 * @return 使用的 region 数（>0），失败返回 -1
 */
int mk_mpu_decompose(umword_t addr, umword_t size,
                  uint8_t max_regions, mk_mpu_cover_t *out);

/* ================================================================
 * Region Slot 管理（供外部使用）
 * ================================================================ */

/**
 * @brief 从任务位图分配一个空闲 MPU region slot
 * @return slot 索引 (0 ~ CONFIG_REGION_NUM-1)，失败返回 -1
 */
int mk_mpu_alloc_region_slot(mk_task_mem_t *mem);

/**
 * @brief 释放 region slot 回位图
 */
void mk_mpu_free_region_slot(mk_task_mem_t *mem, int slot);

/**
 * @brief 统计空闲 region slot 数量
 */
int mk_mpu_count_free_slots(mk_task_mem_t *mem);
