/**
 * @file fs_init.c
 * @author ATShining (1358745329@qq.com)
 * @brief VFS 子系统初始化
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 挂载方案：
 *   /      → ramfs          (根文件系统)
 *   /dev   → devfs          (设备节点)
 *   /data  → littlefs @ ram0 (RAM 块设备，启动时自动分配内存)
 *   /mnt   → littlefs @ flash0_littlefs (Flash 分区，若存在)
 */
#include <vfs.h>
#include <devfs.h>
#include <ramfs.h>
#include <auto_call.h>
#include <util.h>

#if IS_ENABLED(CONFIG_VFS_LITTLEFS)
#include <littlefs_vfs.h>
#endif

#if IS_ENABLED(CONFIG_BLKDEV)
#include <blkdev.h>
#endif

#if IS_ENABLED(CONFIG_VFS)
/**
 * @brief VFS 系统初始化 — 注册文件系统类型并创建默认挂载
 */
static void vfs_system_init(void)
{
    /* 初始化 VFS 核心 */
    vfs_init();

    /* 注册文件系统类型 */
    devfs_init();
    ramfs_init();
#if IS_ENABLED(CONFIG_VFS_LITTLEFS)
    littlefs_init();
#endif

    /* 创建 ramfs 根文件系统 */
    vfs_type_t *ramfs_type = vfs_find_fs_type("ramfs");
    if (ramfs_type)
    {
        vfs_mount("/", ramfs_type, NULL, 0);
    }

    /* 挂载 devfs 到 /dev */
    vfs_type_t *devfs_type = vfs_find_fs_type("devfs");
    if (devfs_type)
    {
        vfs_mount("/dev", devfs_type, NULL, 0);
    }

#if IS_ENABLED(CONFIG_VFS_LITTLEFS)
// #if IS_ENABLED(CONFIG_DRV_RAMBLK)
#if 0
    /*
     * /data: RAM 块设备 + LittleFS
     * 启动时自动分配 RAM，作为运行时文件存储。
     */
    {
        blkdev_t *ram = blkdev_find("ram0");
        if (ram)
        {
            uint32_t blk_cnt = CONFIG_RAMBLK_BLOCK_COUNT;
            blkdev_ioctl(ram, 0x10 /* BLKDEV_IOC_RAM_PREPARE */, &blk_cnt);
            littlefs_mount("/data", "ram0");
            blkdev_put(ram);
        }
    }
#endif

#if 0
    /*
     * /mnt: Flash 分区 + LittleFS
     * 挂载 flash0_littlefs 分区（由 boot_info 分区表创建）。
     * 若分区不存在则跳过（不报错，允许只跑 RAM 配置）。
     */
    {
        blkdev_t *flash_part = blkdev_find("flash0_littlefs");
        if (flash_part)
        {
            littlefs_mount("/mnt", "flash0_littlefs");
            blkdev_put(flash_part);
        }
    }
#endif
#endif /* CONFIG_VFS_LITTLEFS */
}

INIT_STAGE2(vfs_system_init);
#endif /* CONFIG_VFS */
