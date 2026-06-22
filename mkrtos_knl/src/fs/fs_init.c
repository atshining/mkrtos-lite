/**
 * @file fs_init.c
 * @author ATShining (1358745329@qq.com)
 * @brief VFS 子系统初始化
 * @version 0.3
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 挂载方案 (统一通过 vfs_mount_ext)：
 *   /      → ramfs
 *   /dev   → devfs
 *   /data  → littlefs @ ram0
 *   /mnt   → littlefs @ flash0_littlefs
 */
#include <vfs.h>
#include <devfs.h>
#include <ramfs.h>
#include <auto_call.h>
#include <util.h>

#if IS_ENABLED(CONFIG_VFS_LITTLEFS)
#include <littlefs_vfs.h>
#endif

#if IS_ENABLED(CONFIG_VFS_APPFS)
#include <appfs_vfs.h>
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

#if IS_ENABLED(CONFIG_VFS_APPFS)
    appfs_vfs_init();
#endif

    vfs_mount_ext("/", "ramfs", NULL, 0);

    /* 挂载前先创建目录，确保 vfs_readdir 可见 */
    vfs_mkdir("/dev");
    vfs_mount_ext("/dev", "devfs", NULL, 0);

#if IS_ENABLED(CONFIG_VFS_LITTLEFS)
#if IS_ENABLED(CONFIG_DRV_RAMBLK)
    {
        vfs_mkdir("/data");
        int ret = vfs_mount_ext("/data", "littlefs", "ram0", 0);
        if (ret < 0)
        {
            printk("vfs_mount_ext /data failed: %d\n", ret);
        }
    }
#endif

#if 0
    {
        int ret = vfs_mount_ext("/mnt", "littlefs", "flash0_littlefs", 0);
        if (ret < 0)
        {
            printk("vfs_mount_ext /mnt failed: %d\n", ret);
        }
    }
#endif
#endif /* CONFIG_VFS_LITTLEFS */

#if IS_ENABLED(CONFIG_VFS_APPFS)
#if 1
    {
        vfs_mkdir("/app");
        int ret = vfs_mount_ext("/app", "appfs", "flash0_appfs", 0);
        if (ret < 0)
        {
            printk("vfs_mount_ext /app failed: %d\n", ret);
        }
    }
#endif
#endif
}

INIT_STAGE2(vfs_system_init);
#endif /* CONFIG_VFS */
