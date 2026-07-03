/**
 * @file devfs.c
 * @author ATShining (1358745329@qq.com)
 * @brief devfs 设备文件系统实现 — 桥接 chardev/blkdev 到 VFS
 * @version 0.2
 * @date 2026-06-16
 *
 * @copyright Copyright (c) 2024-2026
 *
 */
#include <devfs.h>
#include <chardev.h>
#include <blkdev.h>
#include <string.h>
#include <err.h>
#include <kmem.h>

/* ================================================================
 * devfs 文件系统操作实现
 * ================================================================ */

static int devfs_open(void *fs_priv, mk_vfs_node_t *node, mk_vfs_file_t *file, int flags)
{
    (void)fs_priv;

    if (!node || !file)
    {
        return -EINVAL;
    }

    /* devfs 设备不支持 O_CREAT 等标志 */
    if (flags & O_CREAT)
    {
        return -EROFS;
    }

    /* node->priv 在 lookup 时已设置为 mk_chardev_t* 或 mk_blkdev_t* */
    file->priv = node->priv;

    /* 对字符设备调用 mk_chardev_open，将 flags 传递给驱动 */
    if (node->type == MK_VFS_NODE_CHARDEV)
    {
        mk_chardev_t *cdev = (mk_chardev_t *)node->priv;
        file->poll_wq = &cdev->poll_waiters;
        return mk_chardev_open(cdev, flags);
    }

    /* 块设备：暂不支持 poll 通知 */
    file->poll_wq = NULL;

    return 0;
}

static int devfs_close(void *fs_priv, mk_vfs_file_t *file)
{
    (void)fs_priv;

    if (file && file->node && file->node->type == MK_VFS_NODE_CHARDEV)
    {
        return mk_chardev_close((mk_chardev_t *)file->priv);
    }

    return 0;
}

static ssize_t devfs_read(void *fs_priv, mk_vfs_file_t *file, uint8_t *buf, size_t len)
{
    (void)fs_priv;

    mk_chardev_t *cdev = (mk_chardev_t *)file->priv;
    if (!cdev)
    {
        return -EINVAL;
    }

    return mk_chardev_read(cdev, buf, len, file->flags);
}

static ssize_t devfs_write(void *fs_priv, mk_vfs_file_t *file, const uint8_t *buf, size_t len)
{
    (void)fs_priv;

    mk_chardev_t *cdev = (mk_chardev_t *)file->priv;
    if (!cdev)
    {
        return -EINVAL;
    }

    return mk_chardev_write(cdev, buf, len, file->flags);
}

static int devfs_ioctl(void *fs_priv, mk_vfs_file_t *file, int cmd, void *arg)
{
    (void)fs_priv;

    mk_chardev_t *cdev = (mk_chardev_t *)file->priv;
    if (!cdev)
    {
        return -EINVAL;
    }

    return mk_chardev_ioctl(cdev, cmd, arg);
}

static int devfs_stat(void *fs_priv, mk_vfs_node_t *node, struct stat *buf)
{
    (void)fs_priv;

    if (!node || !buf)
    {
        return -EINVAL;
    }

    memset(buf, 0, sizeof(struct stat));
    buf->st_nlink = 1;
    buf->st_blksize = 1;

    if (node->type == MK_VFS_NODE_DIR)
    {
        buf->st_mode = S_IFDIR | 0555;
        buf->st_size = 0;
    }
    else if (node->type == MK_VFS_NODE_BLKDEV)
    {
        mk_blkdev_t *bdev = (mk_blkdev_t *)node->priv;
        buf->st_mode = S_IFBLK | 0666;
        if (bdev)
        {
            buf->st_blksize = bdev->block_size;
            buf->st_size = bdev->block_size * bdev->block_count;
            buf->st_blocks = bdev->block_count;
        }
    }
    else
    {
        buf->st_mode = S_IFCHR | 0666;
    }

    return 0;
}

/* blkdev foreach 索引查找回调（file-scope） */
struct blkdev_idx_ctx {
    int target;
    int cur;
    mk_blkdev_t *found;
};

static int blkdev_foreach_idx_cb(mk_blkdev_t *dev, void *arg)
{
    struct blkdev_idx_ctx *c = (struct blkdev_idx_ctx *)arg;
    if (c->cur == c->target) { c->found = dev; return 1; }
    c->cur++;
    return 0;
}

static int devfs_readdir(void *fs_priv, mk_vfs_file_t *file, mk_vfs_dirent_t *dirent)
{
    (void)fs_priv;

    if (!file || !dirent)
    {
        return -EINVAL;
    }

    /* file->pos 状态机 (off_t 为无符号类型，使用负值编码状态):
     *   0 (NULL)             → 返回 "."，推进到第一个 chardev
     *   chardev 指针          → 返回 chardev 名，推进到下一个
     *   (off_t)(-2)           → chardev 遍历完，切换到 blkdev 索引 0
     *   (off_t)(-3), (-4)...  → blkdev 遍历中，索引 = -(int)pos - 2
     *   (off_t)(-1)           → 全部遍历结束，返回 -ENOENT
     *
     * 设计要点: blkdev 索引用负值编码 (-3 起始)，避免与 chardev
     * 指针 (>= 0x20000000) 及初始状态 (0) 冲突。
     * 使用 intptr_t 做有符号比较来区分 chardev/blkdev 阶段。 */
    if (file->pos == (off_t)(-1))
    {
        return -ENOENT;
    }

    /* 阶段 1：chardev 遍历
     * pos == 0 (初始) 或 pos 为有效 chardev 指针（>0x20000000），
     * 有符号比较均 > -3。pos == -2 是 blkdev 入口标记，!= -2 已排除。 */
    if (file->pos != (off_t)(-2) && (intptr_t)file->pos > (intptr_t)(-3))
    {
        mk_chardev_t *cdev = (mk_chardev_t *)(umword_t)file->pos;

        if (cdev == NULL)
        {
            /* 起点：返回 "." */
            strncpy(dirent->name, ".", MK_VFS_NAME_MAX - 1);
            dirent->type = MK_VFS_NODE_DIR;
            dirent->size = 0;
            cdev = mk_chardev_first();
            file->pos = cdev ? (off_t)(umword_t)cdev : (off_t)(-2);
            return 0;
        }

        /* 返回当前 chardev 名 */
        strncpy(dirent->name, cdev->name, MK_VFS_NAME_MAX - 1);
        dirent->name[MK_VFS_NAME_MAX - 1] = '\0';
        dirent->type = MK_VFS_NODE_CHARDEV;
        dirent->size = 0;

        {
            mk_chardev_t *next = mk_chardev_next(cdev);
            mk_chardev_put(cdev);
            file->pos = next ? (off_t)(umword_t)next : (off_t)(-2);
        }
        return 0;
    }

    /* 阶段 2：遍历 blkdev（索引方式 + mk_blkdev_foreach 安全遍历）
     * pos == -2 时索引从 0 开始；pos <= -3 时索引 = -(int)pos - 2 */
    {
        struct blkdev_idx_ctx ctx;
        int wanted;

        if (file->pos == (off_t)(-2))
            wanted = 0;
        else
            wanted = -(int)file->pos - 2;

        ctx.target = wanted;
        ctx.cur    = 0;
        ctx.found  = NULL;

        mk_blkdev_foreach(blkdev_foreach_idx_cb, &ctx);

        if (!ctx.found)
        {
            file->pos = (off_t)(-1);
            return -ENOENT;
        }

        strncpy(dirent->name, ctx.found->name, MK_VFS_NAME_MAX - 1);
        dirent->name[MK_VFS_NAME_MAX - 1] = '\0';
        dirent->type = MK_VFS_NODE_BLKDEV;
        dirent->size = 0;

        /* 下一个索引编码为负值: -(wanted + 1) - 2 = -(wanted + 3) */
        file->pos = (off_t)(-(wanted + 1) - 2);
        return 0;
    }
}

static off_t devfs_lseek(void *fs_priv, mk_vfs_file_t *file, off_t offset, int whence)
{
    (void)fs_priv;

    if (!file || !file->node)
    {
        return (off_t)-EINVAL;
    }

    /* 字符设备/块设备文件不支持 seek */
    if (file->node->type == MK_VFS_NODE_CHARDEV ||
        file->node->type == MK_VFS_NODE_BLKDEV)
    {
        return (off_t)-ESPIPE;
    }

    /* 目录文件：允许 SEEK_SET(0) 回退 readdir 游标 */
    if (file->node->type == MK_VFS_NODE_DIR && whence == 0 && offset == 0)
    {
        file->pos = 0; /* 重置游标到起点 */
        return 0;
    }

    return (off_t)-ESPIPE;
}

static mk_vfs_node_t *devfs_lookup(void *fs_priv, mk_vfs_node_t *parent, const char *name)
{
    (void)fs_priv;

    if (!parent || !name)
    {
        return NULL;
    }

    /* devfs 根目录下查找设备 */
    if (parent->type != MK_VFS_NODE_DIR)
    {
        return NULL;
    }

    /* 先查 chardev */
    mk_chardev_t *cdev = mk_chardev_find(name);
    if (cdev)
    {
        mk_vfs_node_t *node = mk_kmem_alloc(sizeof(mk_vfs_node_t));
        if (!node) return NULL;

        mk_vfs_node_init(node, cdev->name, MK_VFS_NODE_CHARDEV);
        node->priv = cdev;
        node->ops = parent->ops;
        node->fs_priv = parent->fs_priv;
        return node;
    }

    /* 再查 blkdev */
    mk_blkdev_t *bdev = mk_blkdev_find(name);
    if (bdev)
    {
        mk_vfs_node_t *node = mk_kmem_alloc(sizeof(mk_vfs_node_t));
        if (!node) return NULL;

        mk_vfs_node_init(node, bdev->name, MK_VFS_NODE_BLKDEV);
        node->priv = bdev;
        node->ops = parent->ops;
        node->fs_priv = parent->fs_priv;
        return node;
    }

    return NULL;
}

static void devfs_release_node(void *fs_priv, mk_vfs_node_t *node)
{
    (void)fs_priv;

    /* devfs 节点是动态创建的，释放内存 */
    if (node)
    {
        if (node->type == MK_VFS_NODE_CHARDEV && node->priv)
            mk_chardev_put((mk_chardev_t *)node->priv);
        else if (node->type == MK_VFS_NODE_BLKDEV && node->priv)
            mk_blkdev_put((mk_blkdev_t *)node->priv);
        mk_kmem_free(node);
    }
}

/* devfs 根节点无需特殊初始化 */
static int devfs_root_init(void *fs_priv, mk_vfs_node_t *root)
{
    (void)fs_priv; (void)root;
    return 0;
}

/* devfs 是只读文件系统，不支持创建 */
static mk_vfs_node_t *devfs_create(void *fs_priv, mk_vfs_node_t *parent, const char *name, int type)
{
    (void)fs_priv; (void)parent; (void)name; (void)type;
    return NULL; /* 只读 */
}

static int devfs_mkdir(void *fs_priv, mk_vfs_node_t *parent, const char *name)
{
    (void)fs_priv; (void)parent; (void)name;
    return -EROFS;
}

static int devfs_rmdir(void *fs_priv, mk_vfs_node_t *parent, const char *name)
{
    (void)fs_priv; (void)parent; (void)name;
    return -EROFS;
}

static int devfs_unlink(void *fs_priv, mk_vfs_node_t *parent, const char *name)
{
    (void)fs_priv; (void)parent; (void)name;
    return -EROFS;
}

static int devfs_rename(void *fs_priv, mk_vfs_node_t *old_parent, const char *old_name,
                        mk_vfs_node_t *new_parent, const char *new_name)
{
    (void)fs_priv; (void)old_parent; (void)old_name;
    (void)new_parent; (void)new_name;
    return -EROFS;
}

/* ================================================================
 * devfs 文件系统操作接口
 * ================================================================ */

static int devfs_truncate(void *fs_priv, mk_vfs_node_t *node, off_t size)
{
    (void)fs_priv;
    (void)node;
    (void)size;
    return -ENOTSUP;
}

static int devfs_poll(void *fs_priv, mk_vfs_file_t *file, int events)
{
    (void)fs_priv;

    if (!file || !file->node)
        return POLLERR;

    /* 字符设备：委托给 mk_chardev_poll */
    if (file->node->type == MK_VFS_NODE_CHARDEV)
    {
        mk_chardev_t *cdev = (mk_chardev_t *)file->priv;
        if (!cdev)
            return POLLERR;
        return mk_chardev_poll(cdev, events);
    }

    /* 块设备：始终就绪 */
    if (file->node->type == MK_VFS_NODE_BLKDEV)
        return events & (POLLIN | POLLOUT);

    return POLLERR;
}

static const mk_vfs_fs_ops_t devfs_ops = {
    .open         = devfs_open,
    .close        = devfs_close,
    .read         = devfs_read,
    .write        = devfs_write,
    .readdir      = devfs_readdir,
    .lseek        = devfs_lseek,
    .ioctl        = devfs_ioctl,
    .poll         = devfs_poll,
    .stat         = devfs_stat,
    .mkdir        = devfs_mkdir,
    .rmdir        = devfs_rmdir,
    .unlink       = devfs_unlink,
    .rename       = devfs_rename,
    .lookup       = devfs_lookup,
    .create       = devfs_create,
    .root_init    = devfs_root_init,
    .release_node = devfs_release_node,
    .truncate     = devfs_truncate,
};

/* ================================================================
 * devfs 文件系统类型
 * ================================================================ */

static mk_vfs_type_t devfs_type = {
    .name = "devfs",
    .ops  = &devfs_ops,
};

/* ================================================================
 * 初始化
 * ================================================================ */

int mk_devfs_init(void)
{
    int ret;

    ret = mk_vfs_register_fs_type(&devfs_type);
    if (ret < 0)
    {
        return ret;
    }

    return 0;
}
