#pragma once

#include <types.h>
#include <util.h>


enum vpage_prot_attrs
{
    VPAGE_PROT_RO = 1, //!< 只读
    VPAGE_PROT_WO = 0x2,
    VPAGE_PROT_RW = VPAGE_PROT_RO | VPAGE_PROT_WO, //!< 读写
    VPAGE_PROT_X = 0x4,
    VPAGE_PROT_RWX = (VPAGE_PROT_RO | VPAGE_PROT_RW | VPAGE_PROT_X), //!< 读写执行
    VPAGE_PROT_N_ACCESS_FLAG = 0x08,                                 //!< 访问是否缺页，设置代表缺页

    VPAGE_PROT_UNCACHE = 0x10, //!< 不使用缓存
    VPAGE_PROT_IN_KNL = 0x20,  //!< 内核中使用
};

enum region_rights
{
    REGION_PRIV = 1,
    REGION_RO = 2,
    REGION_RWX = 3,
};

/*
 * 内存类型标志 — 可 OR 到 region_rights 值上传递给 mpu_calc_regs():
 *
 * REGION_DEVICE: 设备内存 (非缓存, Device-nGnRnE 或等效)
 *   不设置时默认为 Normal 可缓存内存 (Write-Back Write-Allocate)
 *
 * 用法: REGION_RWX | REGION_DEVICE — 可读写执行但不缓存的区域（外设寄存器）
 */
#define REGION_DEVICE   (1U << 7)

typedef struct mk_region_info
{
    umword_t start_addr; //!< 内存申请的开始地址
    umword_t size;       //!< 实际申请的内存大小
#if IS_ENABLED(CONFIG_MPU)
    umword_t block_start_addr; //!< 块申请的开始地址
    umword_t block_size;       //!< 保护的块大小
    umword_t rbar;             //!< mpu保护寄存器信息 (RBAR)
    union
    {
        umword_t rasr;         //!< ARMv7-M: MPU_RASR (size/AP/TEX/SRD)
        umword_t rlar;         //!< ARMv8-M: MPU_RLAR (limit/AttrIndx/EN)
    };
    uint8_t region;            //!< ARMv7-M 子区域禁止位图（SRD）；ARMv8-M 不使用
    uint8_t slot;              //!< region 槽位索引（0 ~ CONFIG_REGION_NUM-1）
#endif
} mk_region_info_t;

#define MPU_PAGE_FAULT_SUPPORT CONFIG_MPU_PAGE_FAULT_SUPPORT
#define MPU_PAGE_FAULT_REGIONS_NUM CONFIG_MPU_PAGE_FAULT_REGIONS_NUM

typedef struct mk_task_mem
{
    mk_region_info_t pt_regions[CONFIG_REGION_NUM];                                    //!< mpu内存保护块
    umword_t pt_regions_bit_map[ROUND_UP(CONFIG_REGION_NUM, sizeof(umword_t) * 8)]; //!< 位图，表示pt_regions的使用情况

    /* 用户态 RAM（由 mk_mpu_mem_alloc 分配，task 级资源） */
    void *usp_ram;                                //!< 用户态 RAM 基址
    size_t usp_ram_size;                          //!< 用户态 RAM 大小
    mk_region_info_t usp_ram_regions[CONFIG_REGION_NUM]; //!< RAM 的 MPU region（最多占用全部硬件 slot）
    uint8_t usp_ram_region_count;                 //!< RAM 占用的 region 数量

    /* 共享内存池映射状态 */
#if CONFIG_SHM_POOL_SIZE > 0
    bool_t       shm_pool_mapped;                  //!< 此 task 是否已映射 shm 池
    mk_region_info_t shm_pool_regions[CONFIG_REGION_NUM]; //!< shm 池 MPU region 描述
    uint8_t      shm_pool_region_count;            //!< shm 池占用的 region 数
#endif
                                                                                    // mln_rbtree_t alloc_tree;                                         //!< 分配了那些内存
#if IS_ENABLED(MPU_PAGE_FAULT_SUPPORT)
    mk_region_info_t *mem_pages_pt_regions[MPU_PAGE_FAULT_REGIONS_NUM]; //!< 用多少个regions模拟缺页
#if MPU_PAGE_FAULT_REGIONS_NUM == 0
#error "MPU_PAGE_FAULT_REGIONS_NUM not is 0."
#endif
    uint8_t pt_regions_sel; //!< 用于确定下次选用那个region进行映射
#endif
} mk_task_mem_t;

void mk_task_mem_init(mk_task_mem_t *mem);
void mk_task_mem_deinit(mk_task_mem_t *mem);

/*
 * 板级 hook: 为每个 task 添加默认 MPU 区域（如 SRAM non-cacheable 等基线配置）。
 *
 * 由 mk_task_mem_init() 调用，各板级代码可通过重定义此弱符号注入默认区域。
 * 默认实现为空（无操作）。
 *
 * @param mem  刚初始化（已 zero）的 task memory 结构体
 */
void mpu_task_add_default_regions(mk_task_mem_t *mem);
