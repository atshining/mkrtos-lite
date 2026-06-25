/**
 * @file fs_init.c
 * @author ATShining (1358745329@qq.com)
 * @brief VFS 子系统初始化
 * @version 0.4
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 挂载方案 (统一通过 vfs_mount_ext)：
 *   /      → littlefs @ flash-spi1 (W25Q128)，失败回退 ramfs
 *   /dev   → devfs
 *   /data  → littlefs @ ram0 (RAM 工作区)
 *   /app   → appfs @ flash0_appfs
 */
#include <vfs.h>
#include <devfs.h>
#include <ramfs.h>
#include <auto_call.h>
#include <util.h>
#include <printk.h>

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

    /*
     * 根文件系统挂载：
     *   优先将 / 挂载到 W25Q128 SPI Flash (littlefs)，
     *   首次启动时 littlefs_vfs 会自动调用 lfs_format 格式化。
     *   若 flash-spi1 不可用，回退到 ramfs。
     */
#if IS_ENABLED(CONFIG_VFS_LITTLEFS) && IS_ENABLED(CONFIG_DRV_W25QXX)
    {
        int ret = vfs_mount_ext("/", "littlefs", "flash-spi1_w25q_fs", 0);
        if (ret < 0)
        {
            printk("fs_init: mount / on flash-spi1_w25q_fs failed (%d), "
                   "fallback to ramfs\n", ret);
            vfs_mount_ext("/", "ramfs", NULL, 0);
        }
        else
        {
            printk("fs_init: / mounted on flash-spi1_w25q_fs (littlefs)\n");
        }
    }
#else
    vfs_mount_ext("/", "ramfs", NULL, 0);
#endif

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
#endif /* CONFIG_VFS_LITTLEFS */

#if IS_ENABLED(CONFIG_VFS_APPFS)
    {
        vfs_mkdir("/app");
        int ret = vfs_mount_ext("/app", "appfs", "flash0_appfs", 0);
        if (ret < 0)
        {
            printk("vfs_mount_ext /app failed: %d\n", ret);
        }
    }
#endif
}

INIT_STAGE2(vfs_system_init);
#endif /* CONFIG_VFS */
