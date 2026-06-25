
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
 * Flash 分区表
 * ================================================================ */

typedef struct flash_part_entry
{
    const char *name;
    uint32_t dev_idx;
    uint32_t start_block;
    uint32_t block_count;
} flash_part_entry_t;

typedef struct flash_dev_desc
{
    const char *name;
    uint32_t block_size;
    uint32_t block_count;
    uint32_t read_size;
    uint32_t write_size;
    uint32_t dev_idx;
} flash_dev_desc_t;

typedef struct flash_part_table
{
    flash_dev_desc_t  devs[FLASH_DEV_MAX];
    int               dev_num;
    flash_part_entry_t entries[FLASH_PART_MAX];
    int               part_num;
} flash_part_table_t;

typedef struct boot_info
{
    mem_list_t mem;
    flash_list_t flash;
    flash_part_table_t part_table;
} boot_info_t;

void (*_main)(const  void *arg);
