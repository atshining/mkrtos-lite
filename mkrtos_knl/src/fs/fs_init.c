/**
 * @file fs_init.c
 * @author ATShining (1358745329@qq.com)
 * @brief VFS 子系统初始化
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 挂载方案：
 *   /      → ramfs          (根文件系统)
 *   /dev   → devfs          (设备节点)
 *   /data  → littlefs @ ram0 (RAM 块设备，按需动态扩展)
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
static void vfs_system_init(void)
{
    vfs_init();

    devfs_init();
    ramfs_init();
#if IS_ENABLED(CONFIG_VFS_LITTLEFS)
    littlefs_init();
#endif

    vfs_type_t *ramfs_type = vfs_find_fs_type("ramfs");
    if (ramfs_type)
        vfs_mount("/", ramfs_type, NULL, 0);

    vfs_type_t *devfs_type = vfs_find_fs_type("devfs");
    if (devfs_type)
        vfs_mount("/dev", devfs_type, NULL, 0);

#if IS_ENABLED(CONFIG_VFS_LITTLEFS)
#if IS_ENABLED(CONFIG_DRV_RAMBLK)
    /* /data: ram0 按需动态扩展，无需预分配 */
    {
        blkdev_t *ram = blkdev_find("ram0");
        if (ram)
        {
            int ret;

            ret = littlefs_mount("/data", "ram0");
            if (ret < 0)
            {
                printk("littlefs_mount ram0 failed: %d\n", ret);
            }
            blkdev_put(ram);
        }
    }
#endif

#if 1
    /* /mnt: Flash littlefs 分区 */
    {
        blkdev_t *flash_part = blkdev_find("flash0_littlefs");
        if (flash_part)
        {
            int ret;

            ret = littlefs_mount("/mnt", "flash0_littlefs");
            if (ret < 0)
            {
                printk("littlefs_mount flash0_littlefs failed: %d\n", ret);
            }
            blkdev_put(flash_part);
        }
    }
#endif
#endif /* CONFIG_VFS_LITTLEFS */
}

INIT_STAGE2(vfs_system_init);
#endif /* CONFIG_VFS */
