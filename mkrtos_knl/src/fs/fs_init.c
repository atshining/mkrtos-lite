/**
 * @file fs_init.c
 * @author ATShining (1358745329@qq.com)
 * @brief VFS 子系统初始化
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <vfs.h>
#include <devfs.h>
#include <ramfs.h>
#include <auto_call.h>
#include <util.h>

#if IS_ENABLED(CONFIG_VFS_LITTLEFS)
#include <littlefs_vfs.h>
#endif

#if IS_ENABLED(CONFIG_VFS)
/**
 * @brief VFS 系统初始化 — 注册文件系统类型并创建默认挂载
 *
 * 在 INIT_STAGE1 阶段调用，确保在 chardev 注册之后、用户线程启动之前执行。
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
    /* 挂载 littlefs 到 /data */
    littlefs_create_mount("/data", CONFIG_VFS_LITTLEFS_BLOCK_COUNT);
#endif
}

INIT_STAGE2(vfs_system_init);
#endif /* CONFIG_VFS */
