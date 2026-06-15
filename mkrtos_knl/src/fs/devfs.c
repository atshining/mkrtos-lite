/**
 * @file devfs.c
 * @author ATShining (1358745329@qq.com)
 * @brief devfs 设备文件系统实现 — 桥接 chardev 到 VFS
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <devfs.h>
#include <chardev.h>
#include <string.h>
#include <err.h>
#include <kmem.h>

/* ================================================================
 * devfs 文件系统操作实现
 * ================================================================ */

static int devfs_open(void *fs_priv, vfs_node_t *node, vfs_file_t *file, int flags)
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

    /* node->priv 在 lookup 时已设置为 chardev_t* */
    file->priv = node->priv;

    return 0;
}

static int devfs_close(void *fs_priv, vfs_file_t *file)
{
    (void)fs_priv;
    (void)file;

    /* 无需额外清理 */
    return 0;
}

static ssize_t devfs_read(void *fs_priv, vfs_file_t *file, uint8_t *buf, size_t len)
{
    (void)fs_priv;

    chardev_t *cdev = (chardev_t *)file->priv;
    if (!cdev)
    {
        return -EINVAL;
    }

    return chardev_read(cdev, buf, len);
}

static ssize_t devfs_write(void *fs_priv, vfs_file_t *file, const uint8_t *buf, size_t len)
{
    (void)fs_priv;

    chardev_t *cdev = (chardev_t *)file->priv;
    if (!cdev)
    {
        return -EINVAL;
    }

    return chardev_write(cdev, buf, len);
}

static int devfs_ioctl(void *fs_priv, vfs_file_t *file, int cmd, void *arg)
{
    (void)fs_priv;

    chardev_t *cdev = (chardev_t *)file->priv;
    if (!cdev)
    {
        return -EINVAL;
    }

    return chardev_ioctl(cdev, cmd, arg);
}

static int devfs_stat(void *fs_priv, vfs_node_t *node, struct stat *buf)
{
    (void)fs_priv;

    if (!node || !buf)
    {
        return -EINVAL;
    }

    memset(buf, 0, sizeof(struct stat));
    buf->st_nlink = 1;
    buf->st_blksize = 1;

    if (node->type == VFS_NODE_DIR)
    {
        buf->st_mode = S_IFDIR | 0555;
        buf->st_size = 0;
    }
    else
    {
        buf->st_mode = S_IFCHR | 0666;
    }

    return 0;
}

static int devfs_readdir(void *fs_priv, vfs_file_t *file, vfs_dirent_t *dirent)
{
    (void)fs_priv;

    if (!file || !dirent)
    {
        return -EINVAL;
    }

    /* file->pos 状态机:
     *   0 (NULL)       → 返回 "."，推进到第一个设备
     *   设备指针       → 返回该设备名，推进到下一个设备
     *   (off_t)(-1)    → 遍历结束，返回 -ENOENT
     */
    if (file->pos == (off_t)(-1))
    {
        return -ENOENT;
    }

    chardev_t *cdev = (chardev_t *)(umword_t)file->pos;

    if (cdev == NULL)
    {
        /* 起点：返回 "." */
        strncpy(dirent->name, ".", VFS_NAME_MAX - 1);
        dirent->type = VFS_NODE_DIR;
        dirent->size = 0;
        cdev = chardev_first();
        file->pos = cdev ? (off_t)(umword_t)cdev : (off_t)(-1);
        return 0;
    }

    /* 返回当前设备名 */
    strncpy(dirent->name, cdev->name, VFS_NAME_MAX - 1);
    dirent->name[VFS_NAME_MAX - 1] = '\0';
    dirent->type = VFS_NODE_CHARDEV;
    dirent->size = 0;

    /* 推进游标 */
    cdev = chardev_next(cdev);
    file->pos = cdev ? (off_t)(umword_t)cdev : (off_t)(-1);

    return 0;
}

static off_t devfs_lseek(void *fs_priv, vfs_file_t *file, off_t offset, int whence)
{
    (void)fs_priv;

    if (!file || !file->node)
    {
        return (off_t)-EINVAL;
    }

    /* 字符设备文件不支持 seek */
    if (file->node->type == VFS_NODE_CHARDEV)
    {
        return (off_t)-ESPIPE;
    }

    /* 目录文件：允许 SEEK_SET(0) 回退 readdir 游标 */
    if (file->node->type == VFS_NODE_DIR && whence == 0 && offset == 0)
    {
        file->pos = 0; /* 重置游标到起点 */
        return 0;
    }

    return (off_t)-ESPIPE;
}

static vfs_node_t *devfs_lookup(void *fs_priv, vfs_node_t *parent, const char *name)
{
    (void)fs_priv;

    if (!parent || !name)
    {
        return NULL;
    }

    /* devfs 根目录下查找设备 */
    if (parent->type != VFS_NODE_DIR)
    {
        return NULL;
    }

    chardev_t *cdev = chardev_find(name);
    if (!cdev)
    {
        return NULL;
    }

    /* 动态创建 vfs_node_t */
    vfs_node_t *node = kmem_alloc(sizeof(vfs_node_t));
    if (!node)
    {
        return NULL;
    }

    vfs_node_init(node, cdev->name, VFS_NODE_CHARDEV);
    node->priv = cdev;           /* 指向已注册的 chardev_t */
    node->ops = parent->ops;     /* 使用 devfs 的 ops */
    node->fs_priv = parent->fs_priv;

    return node;
}

static void devfs_release_node(void *fs_priv, vfs_node_t *node)
{
    (void)fs_priv;

    /* devfs 节点是动态创建的，释放内存 */
    if (node)
    {
        kmem_free(node);
    }
}

/* devfs 根节点无需特殊初始化 */
static int devfs_root_init(void *fs_priv, vfs_node_t *root)
{
    (void)fs_priv; (void)root;
    return 0;
}

/* devfs 是只读文件系统，不支持创建 */
static vfs_node_t *devfs_create(void *fs_priv, vfs_node_t *parent, const char *name, int type)
{
    (void)fs_priv; (void)parent; (void)name; (void)type;
    return NULL; /* 只读 */
}

/* devfs 是只读文件系统，不支持写操作 */
static int devfs_mkdir(void *fs_priv, vfs_node_t *parent, const char *name)
{
    (void)fs_priv; (void)parent; (void)name;
    return -EROFS;
}

static int devfs_rmdir(void *fs_priv, vfs_node_t *parent, const char *name)
{
    (void)fs_priv; (void)parent; (void)name;
    return -EROFS;
}

static int devfs_unlink(void *fs_priv, vfs_node_t *parent, const char *name)
{
    (void)fs_priv; (void)parent; (void)name;
    return -EROFS;
}

static int devfs_rename(void *fs_priv, vfs_node_t *old_parent, const char *old_name,
                        vfs_node_t *new_parent, const char *new_name)
{
    (void)fs_priv; (void)old_parent; (void)old_name;
    (void)new_parent; (void)new_name;
    return -EROFS;
}

/* ================================================================
 * devfs 文件系统操作接口
 * ================================================================ */

static const vfs_fs_ops_t devfs_ops = {
    .open         = devfs_open,
    .close        = devfs_close,
    .read         = devfs_read,
    .write        = devfs_write,
    .readdir      = devfs_readdir,
    .lseek        = devfs_lseek,
    .ioctl        = devfs_ioctl,
    .stat         = devfs_stat,
    .mkdir        = devfs_mkdir,
    .rmdir        = devfs_rmdir,
    .unlink       = devfs_unlink,
    .rename       = devfs_rename,
    .lookup       = devfs_lookup,
    .create       = devfs_create,
    .root_init    = devfs_root_init,
    .release_node = devfs_release_node,
};

/* ================================================================
 * devfs 文件系统类型
 * ================================================================ */

static vfs_type_t devfs_type = {
    .name = "devfs",
    .ops  = &devfs_ops,
};

/* ================================================================
 * 初始化
 * ================================================================ */

int devfs_init(void)
{
    int ret;

    ret = vfs_register_fs_type(&devfs_type);
    if (ret < 0)
    {
        return ret;
    }

    return 0;
}
