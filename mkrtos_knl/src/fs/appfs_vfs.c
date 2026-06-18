/**
 * @file appfs_vfs.c
 * @author ATShining (1358745329@qq.com)
 * @brief appfs VFS 适配层 — 将 appfs 挂载为 VFS 文件系统
 * @version 0.1
 * @date 2026-06-18
 *
 * @copyright Copyright (c) 2026
 *
 * 基于 blkdev 后端桥接 appfs 到 VFS 框架。
 * 通过 BLKDEV_IOC_GET_BASE_ADDR 获取 flash 内存映射基地址，
 * 实现零元数据 RAM 缓存，所有 mem_addr 操作直接访问真实 flash。
 *
 * 设计要点：
 * - fs_priv (vfs_mount_t->priv) 指向 appfs_fs_data_t，含 fs_info_t/blkdev_t/工作缓冲区
 * - node->priv 指向 appfs_node_priv_t，内含 dir_info_t 副本
 * - file->priv 为 appfs_dir_cursor_t（目录遍历）或 NULL（普通文件）
 * - 扁平命名空间，无子目录
 * - 支持 APPFS_IOC_GET_FILE_ADDR 获取文件 flash 地址（XIP）
 */
#include <util.h>
#if IS_ENABLED(CONFIG_VFS_APPFS)

#include <appfs_vfs.h>
#include <appfs.h>
#include <blkdev.h>
#include <string.h>
#include <stddef.h>
#include <err.h>
#include <kmem.h>
#include <printk.h>
#include <fcntl.h>

/* ================================================================
 * 私有数据类型
 * ================================================================ */

/**
 * @brief 节点私有数据 — 文件目录项副本
 */
typedef struct appfs_node_priv
{
    dir_info_t dir;  /* 文件目录项（含 name/block_inx/size） */
} appfs_node_priv_t;

/**
 * @brief 目录遍历游标
 */
typedef struct appfs_dir_cursor
{
    int block_idx;   /* 当前 dirinfo 块索引 */
    int entry_idx;   /* 当前块内条目索引 */
} appfs_dir_cursor_t;

/**
 * @brief appfs 挂载点私有数据
 *
 * 包含 appfs 实例、块设备引用和预分配缓冲区。
 * 通过 vfs_mount_t->priv 访问，生命周期与挂载点一致。
 */
typedef struct appfs_fs_data
{
    fs_info_t fs;         /* appfs 文件系统实例（mem_addr 指向 flash） */
    blkdev_t *bdev;       /* 后端块设备引用 */
    uint8_t *work_buf;    /* 工作缓冲区（block_size 字节） */
    /*
     * 线程安全说明：
     * blkdev_read/write/erase 内部已持有 dev->lock，保证块设备级互斥。
     * appfs 目录操作（lookup/readdir/rename 等）直接访问 mem_addr 指向的
     * 内存映射 flash，暂无需额外锁。未来若支持并发写同一文件，需在此添加 mutex。
     */
} appfs_fs_data_t;

/* ================================================================
 * 辅助宏
 * ================================================================ */

#define SEEK_SET  0
#define SEEK_CUR  1
#define SEEK_END  2

/* ================================================================
 * blkdev → hw_callback_t 桥接实现
 * ================================================================ */

/**
 * @brief 通过 blkdev 读取 flash 块
 */
static int appfs_blkdev_read_block(fs_info_t *fs, int block_inx,
                                    void *buf, int size)
{
    appfs_fs_data_t *fs_data = (appfs_fs_data_t *)((char *)fs -
        offsetof(appfs_fs_data_t, fs));

    return blkdev_read(fs_data->bdev, (uint32_t)block_inx, 0,
                       buf, (uint32_t)size);
}

/**
 * @brief 通过 blkdev 擦除并写入 flash 块
 *
 * Flash 是内存映射的，写入后 mem_addr 立即可见新数据，无需同步缓存。
 */
static int appfs_blkdev_write_and_erase_block(fs_info_t *fs, int block_inx,
                                               void *buf, int size)
{
    appfs_fs_data_t *fs_data = (appfs_fs_data_t *)((char *)fs -
        offsetof(appfs_fs_data_t, fs));
    int ret;

    ret = blkdev_erase(fs_data->bdev, (uint32_t)block_inx);
    if (ret < 0)
    {
        return ret;
    }

    ret = blkdev_write(fs_data->bdev, (uint32_t)block_inx, 0,
                       buf, (uint32_t)size);
    if (ret < 0)
    {
        return ret;
    }

    /* 内存映射 flash：写入后数据已就绪，无需缓存同步 */
    return 0;
}

/**
 * @brief 通过 blkdev 擦除 flash 块
 */
static int appfs_blkdev_erase_block(fs_info_t *fs, int block_inx)
{
    appfs_fs_data_t *fs_data = (appfs_fs_data_t *)((char *)fs -
        offsetof(appfs_fs_data_t, fs));

    return blkdev_erase(fs_data->bdev, (uint32_t)block_inx);
}

/**
 * @brief 硬件初始化（空操作，blkdev 已在 mount_setup 中准备好）
 */
static int appfs_blkdev_init_fs_for_block(fs_info_t *fs)
{
    (void)fs;
    return 0;
}

/* ================================================================
 * 辅助函数
 * ================================================================ */

/**
 * @brief 从 vfs_file_t 或 vfs_node_t 获取 fs_data
 */
static inline appfs_fs_data_t *appfs_get_fs_data(void *fs_priv)
{
    return (appfs_fs_data_t *)fs_priv;
}

/**
 * @brief 从 vfs_node_t 获取节点私有数据
 */
static inline appfs_node_priv_t *appfs_get_node_priv(vfs_node_t *node)
{
    return (appfs_node_priv_t *)node->priv;
}

/* ================================================================
 * vfs_fs_ops_t 回调实现
 * ================================================================ */

/**
 * @brief 根节点初始化 — appfs 是扁平命名空间，根节点无需私有数据
 */
static int appfs_vfs_root_init(void *fs_priv, vfs_node_t *root)
{
    (void)fs_priv;
    root->priv = NULL;
    return 0;
}

/**
 * @brief 节点查找 — 仅在 parent 为根节点时按文件名查找
 *
 * 直接通过 appfs_find_file_by_name 在 flash 上查找。
 */
static vfs_node_t *appfs_vfs_lookup(void *fs_priv, vfs_node_t *parent,
                                     const char *name)
{
    appfs_fs_data_t *fs_data = appfs_get_fs_data(fs_priv);

    /* appfs 无子目录：仅根节点可作为 parent */
    if (parent->type != VFS_NODE_DIR || parent->priv != NULL)
    {
        return NULL;
    }

    const dir_info_t *dir = appfs_find_file_by_name(&fs_data->fs, name);
    if (!dir)
    {
        return NULL;
    }

    /* 分配节点 */
    vfs_node_t *node = kmem_alloc(sizeof(vfs_node_t));
    if (!node)
    {
        return NULL;
    }

    /* 复制名称 */
    size_t name_len = strlen(name) + 1;
    char *name_copy = kmem_alloc(name_len);
    if (!name_copy)
    {
        kmem_free(node);
        return NULL;
    }
    memcpy(name_copy, name, name_len);

    vfs_node_init(node, name_copy, VFS_NODE_FILE);

    appfs_node_priv_t *node_priv = kmem_alloc(sizeof(appfs_node_priv_t));
    if (!node_priv)
    {
        kmem_free((void *)node->name);
        kmem_free(node);
        return NULL;
    }

    memcpy(&node_priv->dir, dir, sizeof(dir_info_t));
    node->priv    = node_priv;
    node->ops     = parent->ops;
    node->fs_priv = fs_priv;

    return node;
}

/**
 * @brief 打开文件/目录
 *
 * 目录：分配游标，从 dirinfo 区域起始位置开始遍历
 * 文件：处理 O_TRUNC 截断，普通文件无需额外私有数据
 */
static int appfs_vfs_open(void *fs_priv, vfs_node_t *node,
                           vfs_file_t *file, int flags)
{
    (void)fs_priv;

    if (node->type == VFS_NODE_DIR)
    {
        appfs_dir_cursor_t *cursor = kmem_alloc(sizeof(appfs_dir_cursor_t));
        if (!cursor)
        {
            return -ENOMEM;
        }
        cursor->block_idx = 0;
        cursor->entry_idx = 0;
        file->priv = cursor;
        file->pos  = 0;
        return 0;
    }

    /* 普通文件：处理 O_TRUNC */
    if (flags & O_TRUNC)
    {
        appfs_fs_data_t *fs_data = appfs_get_fs_data(fs_priv);
        appfs_node_priv_t *node_priv = appfs_get_node_priv(node);

        /* appfs truncate：释放块，保留文件名，block_inx 设为 0 */
        int ret = appfs_file_truncate(&fs_data->fs, &node_priv->dir, 0);
        if (ret < 0)
        {
            return ret;
        }

        /* 重新读取目录项以同步 block_inx 变更 */
        const dir_info_t *updated = appfs_find_file_by_name(
            &fs_data->fs, node->name);
        if (updated)
        {
            memcpy(&node_priv->dir, updated, sizeof(dir_info_t));
        }
    }

    file->priv = NULL;
    file->pos  = 0;
    return 0;
}

/**
 * @brief 关闭文件/目录 — 释放目录游标
 */
static int appfs_vfs_close(void *fs_priv, vfs_file_t *file)
{
    (void)fs_priv;

    if (file->priv)
    {
        kmem_free(file->priv);
        file->priv = NULL;
    }
    return 0;
}

/**
 * @brief 读取文件数据
 *
 * 通过 appfs_read_file 从 flash 读取，内部使用 hw_read_block 回调。
 * 返回实际读取的字节数，读到文件末尾返回 0。
 */
static ssize_t appfs_vfs_read(void *fs_priv, vfs_file_t *file,
                               uint8_t *buf, size_t len)
{
    if (!file || !file->node || file->node->type == VFS_NODE_DIR)
    {
        return -EISDIR;
    }

    appfs_fs_data_t *fs_data = appfs_get_fs_data(fs_priv);
    appfs_node_priv_t *node_priv = appfs_get_node_priv(file->node);

    if ((size_t)file->pos >= (size_t)node_priv->dir.size)
    {
        return 0; /* EOF */
    }

    size_t readable = (size_t)(node_priv->dir.size - file->pos);
    if (len > readable)
    {
        len = readable;
    }

    int ret = appfs_read_file(&fs_data->fs, node_priv->dir.name,
                               buf, (int)len, (int)file->pos);
    if (ret >= 0)
    {
        file->pos += ret;
    }
    return (ssize_t)ret;
}

/**
 * @brief 截断/预分配文件大小
 *
 * 通过 appfs_file_resize 预分配 flash 块。resize 会释放旧块并重新分配，
 * 原有数据不保留。这是 appfs 的设计特性 —— 写前必须通过 truncate 预分配。
 */
static int appfs_vfs_truncate(void *fs_priv, vfs_node_t *node, off_t size)
{
    appfs_fs_data_t *fs_data = appfs_get_fs_data(fs_priv);
    appfs_node_priv_t *node_priv = appfs_get_node_priv(node);

    if ((off_t)node_priv->dir.size == size)
    {
        return 0; /* 大小未变，无需操作 */
    }

    int ret = appfs_file_resize(&fs_data->fs, node_priv->dir.name, (int)size);
    if (ret < 0)
    {
        return ret;
    }

    /* 更新 dir 副本 */
    const dir_info_t *updated = appfs_find_file_by_name(
        &fs_data->fs, node_priv->dir.name);
    if (updated)
    {
        memcpy(&node_priv->dir, updated, sizeof(dir_info_t));
    }
    else
    {
        return -EIO;
    }

    return 0;
}

/**
 * @brief 写入文件数据
 *
 * 通过 appfs_write_file 写入 flash。要求写前已通过 truncate 预分配大小，
 * 写入超出文件大小时返回 -ENOSPC（不允许动态扩容）。
 */
static ssize_t appfs_vfs_write(void *fs_priv, vfs_file_t *file,
                                const uint8_t *buf, size_t len)
{
    if (!file || !file->node || file->node->type == VFS_NODE_DIR)
    {
        return -EISDIR;
    }

    appfs_fs_data_t *fs_data = appfs_get_fs_data(fs_priv);
    appfs_node_priv_t *node_priv = appfs_get_node_priv(file->node);

    /* O_APPEND：定位到文件末尾 */
    if (file->flags & O_APPEND)
    {
        file->pos = node_priv->dir.size;
    }

    /* 不允许动态扩容：写入不能超出已分配的文件大小 */
    if (file->pos + (off_t)len > (off_t)node_priv->dir.size)
    {
        return -ENOSPC;
    }

    /* 零字节写入直接返回 */
    if (len == 0)
    {
        return 0;
    }

    int ret = appfs_write_file(&fs_data->fs, node_priv->dir.name,
                                (void *)buf, (int)len, (int)file->pos);
    if (ret >= 0)
    {
        file->pos += ret;
    }
    return (ssize_t)ret;
}

/**
 * @brief 文件定位
 */
static off_t appfs_vfs_lseek(void *fs_priv, vfs_file_t *file,
                              off_t offset, int whence)
{
    (void)fs_priv;

    if (!file || !file->node || file->node->type == VFS_NODE_DIR)
    {
        return (off_t)-EISDIR;
    }

    appfs_node_priv_t *node_priv = appfs_get_node_priv(file->node);
    off_t new_pos;

    switch (whence)
    {
    case SEEK_SET:
        new_pos = offset;
        break;
    case SEEK_CUR:
        new_pos = file->pos + offset;
        break;
    case SEEK_END:
        new_pos = (off_t)node_priv->dir.size + offset;
        break;
    default:
        return (off_t)-EINVAL;
    }

    if (new_pos < 0)
    {
        return (off_t)-EINVAL;
    }

    file->pos = new_pos;
    return new_pos;
}

/**
 * @brief 读取目录项
 *
 * 通过 appfs_dir_info_get_first/next 直接遍历 flash 上的 dir_info 数组。
 * 跳过 block_inx==0 的空槽位。
 */
static int appfs_vfs_readdir(void *fs_priv, vfs_file_t *file,
                              vfs_dirent_t *dirent)
{
    if (!file || !file->node || file->node->type != VFS_NODE_DIR)
    {
        return -ENOTDIR;
    }

    appfs_fs_data_t *fs_data = appfs_get_fs_data(fs_priv);

    if (!file->priv)
    {
        return -ENOENT;
    }

    appfs_dir_cursor_t *cursor = (appfs_dir_cursor_t *)file->priv;
    const dir_info_t *dir;

    if (file->pos == 0)
    {
        /* 首次遍历：从 dirinfo 起始位置开始 */
        dir = appfs_dir_info_get_first(&fs_data->fs);
    }
    else
    {
        /* 从上一次返回的条目之后继续遍历 */
        unsigned long base = fs_data->fs.mem_addr +
            (fs_data->fs.save.dirinfo_inx + cursor->block_idx) *
            fs_data->fs.save.block_size;

        const dir_info_t *cur = (const dir_info_t *)base +
                                 cursor->entry_idx;
        dir = appfs_dir_info_get_next(&fs_data->fs, cur);
    }

    if (!dir)
    {
        return -ENOENT;
    }

    /* 推进游标：计算 dir 在 dirinfo 区域中的位置 */
    unsigned long dir_addr = (unsigned long)dir;
    unsigned long dirinfo_start = fs_data->fs.mem_addr +
        fs_data->fs.save.dirinfo_inx * fs_data->fs.save.block_size;
    unsigned long offset = dir_addr - dirinfo_start;

    cursor->block_idx = (int)(offset / fs_data->fs.save.block_size);
    cursor->entry_idx = (int)((offset % fs_data->fs.save.block_size) /
                              sizeof(dir_info_t));

    /* 填充目录项 */
    strncpy(dirent->name, dir->name, sizeof(dirent->name) - 1);
    dirent->name[sizeof(dirent->name) - 1] = '\0';
    dirent->type = VFS_NODE_FILE;
    dirent->size = dir->size;

    file->pos++;
    return 0;
}

/**
 * @brief IO 控制
 *
 * 支持命令：
 *   APPFS_IOC_GET_FILE_ADDR — 获取文件在 flash 中的绝对地址（用于 XIP）
 *   其他命令 — 返回 -ENOTTY
 */
static int appfs_vfs_ioctl(void *fs_priv, vfs_file_t *file,
                            int cmd, void *arg)
{
    if (!file || !file->node)
    {
        return -EINVAL;
    }

    appfs_fs_data_t *fs_data = appfs_get_fs_data(fs_priv);

    switch (cmd)
    {
    case APPFS_IOC_GET_FILE_ADDR:
    {
        if (!arg || file->node->type == VFS_NODE_DIR)
        {
            return -EINVAL;
        }

        appfs_node_priv_t *node_priv = appfs_get_node_priv(file->node);
        appfs_file_addr_t *addr_info = (appfs_file_addr_t *)arg;

        addr_info->addr = appfs_get_file_addr(&fs_data->fs,
                                               &node_priv->dir);
        addr_info->size = (size_t)node_priv->dir.size;
        return 0;
    }

    case APPFS_IOC_ARRANGE_FILES:
    {
        /* 整理整个文件系统的碎片 */
        return appfs_arrange_files(&fs_data->fs);
    }

    default:
        return -ENOTTY;
    }
}

/**
 * @brief 获取文件/目录信息
 */
static int appfs_vfs_stat(void *fs_priv, vfs_node_t *node,
                           struct stat *buf)
{
    if (!node || !buf)
    {
        return -EINVAL;
    }

    appfs_fs_data_t *fs_data = appfs_get_fs_data(fs_priv);

    memset(buf, 0, sizeof(*buf));

    if (node->type == VFS_NODE_DIR)
    {
        buf->st_mode = S_IFDIR | 0755;
        buf->st_size = 0;
    }
    else
    {
        buf->st_mode = S_IFREG | 0644;
        appfs_node_priv_t *node_priv = appfs_get_node_priv(node);
        buf->st_size = node_priv->dir.size;
    }

    buf->st_nlink   = 1;
    buf->st_blksize = fs_data->fs.save.block_size;

    return 0;
}

/**
 * @brief 创建文件 — 仅支持普通文件（appfs 无子目录）
 */
static vfs_node_t *appfs_vfs_create(void *fs_priv, vfs_node_t *parent,
                                     const char *name, int type)
{
    /* 仅支持在根目录下创建文件 */
    if (parent->type != VFS_NODE_DIR || parent->priv != NULL)
    {
        return NULL;
    }

    if (type == VFS_NODE_DIR)
    {
        return NULL; /* appfs 不支持子目录 */
    }

    appfs_fs_data_t *fs_data = appfs_get_fs_data(fs_priv);

    /* 创建空文件（size=0，不分配数据块） */
    int ret = appfs_create_file(&fs_data->fs, name, 0);
    if (ret < 0)
    {
        return NULL;
    }

    /* 查找刚创建的文件 */
    const dir_info_t *dir = appfs_find_file_by_name(&fs_data->fs, name);
    if (!dir)
    {
        return NULL;
    }

    /* 分配节点 */
    vfs_node_t *node = kmem_alloc(sizeof(vfs_node_t));
    if (!node)
    {
        return NULL;
    }

    /* 复制名称 */
    size_t name_len = strlen(name) + 1;
    char *name_copy = kmem_alloc(name_len);
    if (!name_copy)
    {
        kmem_free(node);
        return NULL;
    }
    memcpy(name_copy, name, name_len);

    vfs_node_init(node, name_copy, VFS_NODE_FILE);

    appfs_node_priv_t *node_priv = kmem_alloc(sizeof(appfs_node_priv_t));
    if (!node_priv)
    {
        kmem_free((void *)node->name);
        kmem_free(node);
        return NULL;
    }

    memcpy(&node_priv->dir, dir, sizeof(dir_info_t));
    node->priv    = node_priv;
    node->ops     = parent->ops;
    node->fs_priv = fs_priv;

    return node;
}

/**
 * @brief 删除文件
 */
static int appfs_vfs_unlink(void *fs_priv, vfs_node_t *parent,
                             const char *name)
{
    (void)parent;

    appfs_fs_data_t *fs_data = appfs_get_fs_data(fs_priv);
    return appfs_delete_file(&fs_data->fs, name);
}

/**
 * @brief 重命名文件
 *
 * 直接修改 flash 上 dirinfo 条目的 name 字段。
 * appfs 不支持跨目录 rename（无子目录结构）。
 */
static int appfs_vfs_rename(void *fs_priv, vfs_node_t *old_parent,
                             const char *old_name,
                             vfs_node_t *new_parent,
                             const char *new_name)
{
    (void)old_parent;
    (void)new_parent;

    appfs_fs_data_t *fs_data = appfs_get_fs_data(fs_priv);

    /* 检查新文件名是否已存在 */
    if (appfs_find_file_by_name(&fs_data->fs, new_name))
    {
        return -EEXIST;
    }

    /* 查找旧文件 */
    const dir_info_t *old_dir = appfs_find_file_by_name(&fs_data->fs,
                                                         old_name);
    if (!old_dir)
    {
        return -ENOENT;
    }

    /* 通过 appfs_write_dirinfo 更新名称：
     * 使用 hw_read_block→修改→hw_write_and_erase_block 写回 flash */
    dir_info_t new_info;
    memcpy(&new_info, old_dir, sizeof(dir_info_t));
    strncpy(new_info.name, new_name, APPFS_FILE_NAME_MAX);
    new_info.name[APPFS_FILE_NAME_MAX - 1] = '\0';

    /* 找到旧条目在 flash 中的位置并写回 */
    int block_size = fs_data->fs.save.block_size;
    for (int i = 0; i < fs_data->fs.save.dirinfo_nr; i++)
    {
        int block = fs_data->fs.save.dirinfo_inx + i;
        int ret = fs_data->fs.cb.hw_read_block(&fs_data->fs, block,
                                                fs_data->work_buf,
                                                block_size);
        if (ret < 0)
        {
            return ret;
        }

        int entries = block_size / (int)sizeof(dir_info_t);
        for (int j = 0; j < entries; j++)
        {
            dir_info_t *entry = &((dir_info_t *)fs_data->work_buf)[j];
            if (strcmp(entry->name, old_name) == 0)
            {
                *entry = new_info;
                ret = fs_data->fs.cb.hw_write_and_erase_block(
                    &fs_data->fs, block, fs_data->work_buf, block_size);
                return ret;
            }
        }
    }

    return -ENOENT;
}

/**
 * @brief 创建目录 — 不支持（扁平命名空间）
 */
static int appfs_vfs_mkdir(void *fs_priv, vfs_node_t *parent,
                            const char *name)
{
    (void)fs_priv;
    (void)parent;
    (void)name;
    return -ENOTSUP;
}

/**
 * @brief 删除目录 — 不支持（扁平命名空间）
 */
static int appfs_vfs_rmdir(void *fs_priv, vfs_node_t *parent,
                            const char *name)
{
    (void)fs_priv;
    (void)parent;
    (void)name;
    return -ENOTSUP;
}

/**
 * @brief 释放节点 — 释放私有数据和节点本身
 */
static void appfs_vfs_release_node(void *fs_priv, vfs_node_t *node)
{
    (void)fs_priv;

    if (node->priv)
    {
        kmem_free(node->priv);
        node->priv = NULL;
    }
    if (node->name)
    {
        kmem_free((void *)node->name);
    }
    kmem_free(node);
}

/**
 * @brief 挂载设置 — 从 blkdev 初始化 appfs 实例
 *
 * 流程：
 *   1. 查找块设备并获取 flash 基地址和几何信息
 *   2. 分配 fs_data 和工作缓冲区
 *   3. 设置 fs_info_t（mem_addr 指向 flash 基地址）
 *   4. 读取超级块：若已格式化则初始化，否则自动格式化
 *   5. 返回 fs_priv
 */
static void *appfs_vfs_mount_setup(const char *drv_name, int flags)
{
    (void)flags;

    if (!drv_name)
    {
        printk("appfs: mount_setup drv_name is NULL\n");
        return NULL;
    }

    /* 1. 查找块设备 */
    blkdev_t *bdev = blkdev_find(drv_name);
    if (!bdev)
    {
        printk("appfs: blkdev_find(%s) failed\n", drv_name);
        return NULL;
    }

    /* 2. 获取 flash 内存映射基地址 */
    uint32_t base_addr = 0;
    int ret = blkdev_ioctl(bdev, BLKDEV_IOC_GET_BASE_ADDR, &base_addr);
    if (ret < 0 || base_addr == 0)
    {
        printk("appfs: BLKDEV_IOC_GET_BASE_ADDR failed for %s (ret=%d)\n",
               drv_name, ret);
        blkdev_put(bdev);
        return NULL;
    }

    /* 3. 获取块设备几何信息 */
    blkdev_geom_t geom;
    ret = blkdev_ioctl(bdev, BLKDEV_IOC_GET_GEOM, &geom);
    if (ret < 0)
    {
        printk("appfs: BLKDEV_IOC_GET_GEOM failed for %s (ret=%d)\n",
               drv_name, ret);
        blkdev_put(bdev);
        return NULL;
    }

    /* 4. 分配 fs_data */
    appfs_fs_data_t *fs_data = kmem_alloc(sizeof(appfs_fs_data_t));
    if (!fs_data)
    {
        printk("appfs: kmem_alloc fs_data failed\n");
        blkdev_put(bdev);
        return NULL;
    }
    memset(fs_data, 0, sizeof(*fs_data));

    /* 5. 分配工作缓冲区 */
    fs_data->work_buf = kmem_alloc(geom.block_size);
    if (!fs_data->work_buf)
    {
        printk("appfs: kmem_alloc work_buf failed\n");
        kmem_free(fs_data);
        blkdev_put(bdev);
        return NULL;
    }

    /* 6. 初始化 fs_info_t */
    fs_data->bdev                = bdev;
    fs_data->fs.mem_addr         = (unsigned long)base_addr;
    fs_data->fs.buf              = (uint32_t *)fs_data->work_buf;
    fs_data->fs.cb.hw_read_block = appfs_blkdev_read_block;
    fs_data->fs.cb.hw_write_and_erase_block =
        appfs_blkdev_write_and_erase_block;
    fs_data->fs.cb.hw_erase_block         = appfs_blkdev_erase_block;
    fs_data->fs.cb.hw_init_fs_for_block   = appfs_blkdev_init_fs_for_block;
    fs_data->fs.save.block_size           = (int)geom.block_size;
    fs_data->fs.save.block_nr             = (int)geom.block_count;

    /* 7. 读取超级块，检查是否已格式化 */
    ret = blkdev_read(bdev, 0, 0, fs_data->work_buf,
                      (uint32_t)geom.block_size);
    if (ret < 0)
    {
        printk("appfs: read superblock failed (ret=%d)\n", ret);
        kmem_free(fs_data->work_buf);
        kmem_free(fs_data);
        blkdev_put(bdev);
        return NULL;
    }

    fs_info_save_t *save = (fs_info_save_t *)fs_data->work_buf;
    if (strncmp(save->magic, APPFS_MAGIC, sizeof(save->magic)) == 0)
    {
        /* 已格式化：复制超级块，调用 appfs_init */
        memcpy(&fs_data->fs.save, save, sizeof(fs_info_save_t));
        appfs_init(&fs_data->fs);
    }
    else
    {
        /* 未格式化：自动格式化 */
        printk("appfs: %s not formatted, auto-formatting...\n", drv_name);
        int file_nr = CONFIG_VFS_APPFS_MAX_FILES;
        ret = appfs_format(&fs_data->fs, file_nr);
        if (ret < 0)
        {
            printk("appfs: auto-format failed (ret=%d)\n", ret);
            kmem_free(fs_data->work_buf);
            kmem_free(fs_data);
            blkdev_put(bdev);
            return NULL;
        }
        appfs_init(&fs_data->fs);
    }

    printk("appfs: mounted %s at 0x%lx, %d blocks x %d bytes\n",
           drv_name, (unsigned long)base_addr,
           fs_data->fs.save.block_nr, fs_data->fs.save.block_size);

    return fs_data;
}

/**
 * @brief 格式化 — 用于 mkfs shell 命令
 */
static int appfs_vfs_format(void *fs_priv, const char *drv_name,
                             int argc, char *argv[])
{
    (void)fs_priv;

    int file_nr = CONFIG_VFS_APPFS_MAX_FILES;

    /* 从参数解析 max_files（可选） */
    if (argc > 0 && argv && argv[0])
    {
        file_nr = 0;
        for (char *p = argv[0]; *p; p++)
        {
            if (*p >= '0' && *p <= '9')
            {
                file_nr = file_nr * 10 + (*p - '0');
            }
        }
        if (file_nr <= 0)
        {
            file_nr = CONFIG_VFS_APPFS_MAX_FILES;
        }
    }

    blkdev_t *bdev = blkdev_find(drv_name);
    if (!bdev)
    {
        printk("appfs: format: blkdev_find(%s) failed\n", drv_name);
        return -ENODEV;
    }

    /* 获取几何信息 */
    blkdev_geom_t geom;
    int ret = blkdev_ioctl(bdev, BLKDEV_IOC_GET_GEOM, &geom);
    if (ret < 0)
    {
        printk("appfs: format: get geom failed (ret=%d)\n", ret);
        blkdev_put(bdev);
        return ret;
    }

    /* 获取基地址 */
    uint32_t base_addr = 0;
    ret = blkdev_ioctl(bdev, BLKDEV_IOC_GET_BASE_ADDR, &base_addr);
    if (ret < 0 || base_addr == 0)
    {
        printk("appfs: format: get base addr failed (ret=%d)\n", ret);
        blkdev_put(bdev);
        return -ENOSYS;
    }

    /* 分配临时 fs_data（fs_info_t 为首成员，container_of 可正确回退） */
    appfs_fs_data_t *tmp = kmem_alloc(sizeof(appfs_fs_data_t));
    if (!tmp)
    {
        blkdev_put(bdev);
        return -ENOMEM;
    }
    memset(tmp, 0, sizeof(*tmp));

    uint8_t *work_buf = kmem_alloc(geom.block_size);
    if (!work_buf)
    {
        kmem_free(tmp);
        blkdev_put(bdev);
        return -ENOMEM;
    }

    tmp->bdev                           = bdev;
    tmp->work_buf                       = work_buf;
    tmp->fs.mem_addr                    = (unsigned long)base_addr;
    tmp->fs.buf                         = (uint32_t *)work_buf;
    tmp->fs.cb.hw_read_block            = appfs_blkdev_read_block;
    tmp->fs.cb.hw_write_and_erase_block = appfs_blkdev_write_and_erase_block;
    tmp->fs.cb.hw_erase_block           = appfs_blkdev_erase_block;
    tmp->fs.cb.hw_init_fs_for_block     = appfs_blkdev_init_fs_for_block;
    tmp->fs.save.block_size             = (int)geom.block_size;
    tmp->fs.save.block_nr               = (int)geom.block_count;

    ret = appfs_format(&tmp->fs, file_nr);

    kmem_free(work_buf);
    kmem_free(tmp);
    blkdev_put(bdev);

    if (ret < 0)
    {
        printk("appfs: format failed (ret=%d)\n", ret);
    }
    else
    {
        printk("appfs: formatted %s (%d files)\n", drv_name, file_nr);
    }
    return ret;
}

/* ================================================================
 * vfs_fs_ops_t 实例
 * ================================================================ */

static const vfs_fs_ops_t appfs_ops = {
    .open         = appfs_vfs_open,
    .close        = appfs_vfs_close,
    .read         = appfs_vfs_read,
    .write        = appfs_vfs_write,
    .readdir      = appfs_vfs_readdir,
    .lseek        = appfs_vfs_lseek,
    .ioctl        = appfs_vfs_ioctl,
    .stat         = appfs_vfs_stat,
    .mkdir        = appfs_vfs_mkdir,
    .rmdir        = appfs_vfs_rmdir,
    .unlink       = appfs_vfs_unlink,
    .rename       = appfs_vfs_rename,
    .lookup       = appfs_vfs_lookup,
    .create       = appfs_vfs_create,
    .root_init    = appfs_vfs_root_init,
    .release_node = appfs_vfs_release_node,
    .mount_setup  = appfs_vfs_mount_setup,
    .format       = appfs_vfs_format,
    .truncate     = appfs_vfs_truncate,
};

/* ================================================================
 * vfs_type_t 实例
 * ================================================================ */

static vfs_type_t appfs_type = {
    .name = "appfs",
    .ops  = &appfs_ops,
};

/* ================================================================
 * 初始化
 * ================================================================ */

int appfs_vfs_init(void)
{
    return vfs_register_fs_type(&appfs_type);
}

#endif /* CONFIG_VFS_APPFS */
