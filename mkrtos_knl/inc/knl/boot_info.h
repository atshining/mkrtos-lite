
#pragma once

#define MEM_NODES_NUM 4
#define FLASH_NODES_NUM 4

/* 分区表最大条目数 */
#define FLASH_PART_MAX 16
#define FLASH_DEV_MAX 4

typedef struct mem_node
{
    addr_t addr;       //!< 开始地址
    size_t size;       //!< 大小
    int speed;         //!< 内存速度
    bool_t is_sys_mem; //!< 系统内存
} mem_node_t;
typedef struct mem_list
{
    mem_node_t mem_list[MEM_NODES_NUM];
    int mem_num;
} mem_list_t;
typedef struct flash_list
{
    mem_node_t flash_list[FLASH_NODES_NUM];
    int flash_num;
} flash_list_t;

/* ================================================================
 * Flash 分区表 — 由 Bootloader 填充，内核自动解析
 * 替代原来的 flash_layer（功能重复）
 * ================================================================ */

/**
 * @brief 分区条目
 */
typedef struct flash_part_entry
{
    const char *name;           /* 分区名（如 "littlefs", "config"） */
    uint32_t dev_idx;           /* Flash 设备索引（0, 1, ...） */
    uint32_t start_block;       /* 起始逻辑块号 */
    uint32_t block_count;       /* 块数 */
} flash_part_entry_t;

/**
 * @brief Flash 设备信息
 */
typedef struct flash_dev_desc
{
    const char *name;           /* 设备名（如 "flash0"） */
    uint32_t block_size;        /* 逻辑块大小 */
    uint32_t block_count;       /* 总块数 */
    uint32_t read_size;         /* 最小读大小 */
    uint32_t write_size;        /* 最小写大小 */
    uint32_t dev_idx;           /* 设备索引 */
} flash_dev_desc_t;

/**
 * @brief 分区表
 */
typedef struct flash_part_table
{
    flash_dev_desc_t  devs[FLASH_DEV_MAX];      /* 设备描述 */
    int               dev_num;                   /* 设备数 */
    flash_part_entry_t entries[FLASH_PART_MAX];  /* 分区条目 */
    int               part_num;                  /* 分区数 */
} flash_part_table_t;

typedef struct boot_info
{
    mem_list_t mem;
    flash_list_t flash;
    flash_part_table_t part_table;               /* 分区表（可能为空） */
} mk_boot_info_t;
