/**
 * @file blkdev_boot.c
 * @author ATShining (1358745329@qq.com)
 * @brief 从 boot_info 分区表自动创建 blkdev 分区
 * @version 0.2
 * @date 2026-06-16
 *
 * @copyright Copyright (c) 2026
 *
 * 初始化流程：
 *   1. Flash 驱动注册物理设备（如 flash0，INIT_HIGH_HAD 103 阶段）
 *   2. blkdev_boot_init 读取 boot_info.part_table，自动创建分区（INIT_STAGE1 105 阶段）
 *   3. VFS/devfs 初始化（INIT_STAGE2 109 阶段），分区自动出现在 /dev/
 *
 * Bootloader 填充的分区表示例：
 *   boot_info.part_table.devs[0] = { "flash0", 16384, 48, 1, 4, 0 };
 *   boot_info.part_table.entries[0] = { "littlefs", 0, 16, 20 };
 *   boot_info.part_table.dev_num = 1;
 *   boot_info.part_table.part_num = 1;
 *
 * 则自动生成：
 *   /dev/flash0           (物理设备, 驱动注册)
 *   /dev/flash0_littlefs  (分区, 此文件创建)
 */

#include <util.h>
#if IS_ENABLED(CONFIG_BLKDEV)

#include <blkdev.h>
#include <boot_info.h>
#include <arch.h>
#include <auto_call.h>
#include <printk.h>
#include <string.h>
#include <kmem.h>

/**
 * @brief 从 boot_info 分区表自动创建 blkdev 分区和同步几何参数
 */
static void blkdev_boot_init(void)
{
    boot_info_t *info = arch_get_boot_info();
    flash_part_table_t *pt;

    if (!info)
        return;

    pt = &info->part_table;
    if (pt->dev_num == 0)
        return;

    printk("blkdev: parsing partition table (%d dev, %d part)\n",
           pt->dev_num, pt->part_num);

    /*
     * 步骤 1：将 boot_info 中的设备几何参数同步到已注册的 blkdev。
     * flash 驱动注册时几何参数可能未填，由 boot_info 统一指定。
     * 当 block_count == 0 (DRIVER 标记) 时跳过覆盖，保留驱动自检值。
     */
    for (int d = 0; d < pt->dev_num; d++)
    {
        blkdev_t *dev = blkdev_find(pt->devs[d].name);
        if (!dev) continue;

        dev->block_size  = pt->devs[d].block_size;
        /* DRIVER: 驱动自行检测容量，不覆盖 */
        if (pt->devs[d].block_count != 0)
            dev->block_count = pt->devs[d].block_count;
        dev->read_size   = pt->devs[d].read_size;
        dev->write_size  = pt->devs[d].write_size;

        blkdev_put(dev);
    }

    /* 步骤 2：为每个分区条目创建 blkdev 分区子设备 */
    for (int i = 0; i < pt->part_num; i++)
    {
        flash_part_entry_t *entry = &pt->entries[i];
        blkdev_t *parent;
        char buf[32];
        char *part_name;
        blkdev_partition_t *part;

        /* 查找父设备 */
        if ((int)entry->dev_idx >= pt->dev_num)
        {
            printk("blkdev: partition '%s' dev_idx %d out of range\n",
                   entry->name ? entry->name : "?", entry->dev_idx);
            continue;
        }

        parent = blkdev_find(pt->devs[entry->dev_idx].name);
        if (!parent)
        {
            printk("blkdev: partition '%s' parent '%s' not found\n",
                   entry->name ? entry->name : "?",
                   pt->devs[entry->dev_idx].name);
            continue;
        }

        /* 构建分区名到临时缓冲区 */
        {
            const char *pn = pt->devs[entry->dev_idx].name;
            const char *en = entry->name ? entry->name : "?";
            int len = 0;

            while (*pn && len < (int)sizeof(buf) - 1)
                buf[len++] = *pn++;
            if (len < (int)sizeof(buf) - 1)
                buf[len++] = '_';
            while (*en && len < (int)sizeof(buf) - 1)
                buf[len++] = *en++;
            buf[len] = '\0';
        }

        /* 复制名字到堆 — blkdev 保存的是指针 */
        part_name = kmem_alloc(strlen(buf) + 1);
        if (!part_name)
        {
            printk("blkdev: no memory for name '%s'\n", buf);
            blkdev_put(parent);
            continue;
        }
        memcpy(part_name, buf, strlen(buf) + 1);

        /* 分配分区结构体 */
        part = kmem_alloc(sizeof(blkdev_partition_t));
        if (!part)
        {
            printk("blkdev: no memory for partition '%s'\n", part_name);
            kmem_free(part_name);
            blkdev_put(parent);
            continue;
        }

        /* FILL: block_count==0 时使用父设备剩余空间 */
        uint32_t part_count = entry->block_count;
        if (part_count == 0)
        {
            if (parent->block_count > entry->start_block)
                part_count = parent->block_count - entry->start_block;
            else
            {
                printk("blkdev: partition '%s' has no space left on '%s'\n",
                       part_name, pt->devs[entry->dev_idx].name);
                kmem_free(part_name);
                kmem_free(part);
                blkdev_put(parent);
                continue;
            }
        }

        /* 创建分区 */
        int ret = blkdev_partition_create(parent, part_name,
                                           entry->start_block,
                                           part_count, part);
        blkdev_put(parent);

        if (ret < 0)
        {
            printk("blkdev: failed to create partition '%s' (ret=%d)\n",
                   part_name, ret);
            kmem_free(part_name);
            kmem_free(part);
            continue;
        }

        printk("blkdev: partition '%s' created (start=%d count=%d)\n",
               part_name, entry->start_block, part_count);
    }
}

INIT_STAGE1(blkdev_boot_init);

#endif /* CONFIG_BLKDEV */
