/**
 * @file ramfs.c
 * @author ATShining (1358745329@qq.com)
 * @brief ramfs 极简 RAM 文件系统实现 — 基于 kmem + slist
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <ramfs.h>
#include <string.h>
#include <err.h>
#include <kmem.h>

/* ================================================================
 * 内部数据结构
 * ================================================================ */

/* 文件数据 */
typedef struct ramfs_file_data
{
    uint8_t *data;      /* 文件内容缓冲区 */
    size_t size;        /* 当前大小 */
    size_t capacity;    /* 已分配容量 */
} ramfs_file_data_t;

/* 目录数据 */
typedef struct ramfs_dir_data
{
    slist_head_t children;  /* 子节点链表 */
} ramfs_dir_data_t;

/* 目录遍历游标（用于 readdir） */
typedef struct ramfs_dir_cursor
{
    slist_head_t *next; /* 下一个要返回的节点 */
} ramfs_dir_cursor_t;

/* 文件数据块扩展步长 */
#define RAMFS_BLOCK_SIZE 64

/* ================================================================
 * 辅助函数
 * ================================================================ */

/**
 * @brief 在目录的子节点链表中按名称查找
 */
static vfs_node_t *ramfs_find_child(vfs_node_t *parent, const char *name)
{
    ramfs_dir_data_t *dir;
    vfs_node_t *child;
    int count = 0;

    if (!parent || !name)
    {
        return NULL;
    }

    dir = (ramfs_dir_data_t *)parent->priv;
    if (!dir)
    {
        return NULL;
    }

    slist_foreach(child, &dir->children, node)
    {
        count++;
        if (child->name && strcmp(child->name, name) == 0)
        {
            return child;
        }
    }
    return NULL;
}

/**
 * @brief 检查目录是否为空
 */
static int ramfs_dir_is_empty(vfs_node_t *dir_node)
{
    ramfs_dir_data_t *dir = (ramfs_dir_data_t *)dir_node->priv;
    if (!dir) return 1;
    return slist_is_empty(&dir->children);
}

/* ================================================================
 * ramfs 文件系统操作实现
 * ================================================================ */

static int ramfs_open(void *fs_priv, vfs_node_t *node, vfs_file_t *file, int flags)
{
    (void)fs_priv;

    if (!node || !file)
    {
        return -EINVAL;
    }

    /* 目录打开：创建遍历游标 */
    if (node->type == VFS_NODE_DIR)
    {
        ramfs_dir_cursor_t *cursor = kmem_alloc(sizeof(ramfs_dir_cursor_t));
        if (!cursor)
        {
            return -ENOMEM;
        }

        ramfs_dir_data_t *dir = (ramfs_dir_data_t *)node->priv;
        cursor->next = slist_first(&dir->children);
        file->priv = cursor;
    }
    else
    {
        /* 普通文件：O_TRUNC 时清空内容 */
        if ((flags & O_TRUNC) && node->priv)
        {
            ramfs_file_data_t *fd = (ramfs_file_data_t *)node->priv;
            fd->size = 0;
        }
        file->priv = NULL; /* 普通文件不需要额外私有数据 */
    }

    return 0;
}

static int ramfs_close(void *fs_priv, vfs_file_t *file)
{
    (void)fs_priv;

    if (!file)
    {
        return -EINVAL;
    }

    /* 目录文件需要释放游标 */
    if (file->priv)
    {
        kmem_free(file->priv);
        file->priv = NULL;
    }

    return 0;
}

static ssize_t ramfs_read(void *fs_priv, vfs_file_t *file, uint8_t *buf, size_t len)
{
    (void)fs_priv;

    if (!file || !buf || !file->node)
    {
        return -EINVAL;
    }

    if (file->node->type == VFS_NODE_DIR)
    {
        return -EISDIR;
    }

    ramfs_file_data_t *fd = (ramfs_file_data_t *)file->node->priv;
    if (!fd || !fd->data)
    {
        return 0;
    }

    /* 检查读取范围 */
    if ((size_t)file->pos >= fd->size)
    {
        return 0; /* EOF */
    }

    size_t remain = fd->size - (size_t)file->pos;
    size_t to_read = len < remain ? len : remain;

    memcpy(buf, fd->data + file->pos, to_read);
    file->pos += (off_t)to_read;

    return (ssize_t)to_read;
}

static ssize_t ramfs_write(void *fs_priv, vfs_file_t *file, const uint8_t *buf, size_t len)
{
    (void)fs_priv;

    if (!file || !buf || !file->node)
    {
        return -EINVAL;
    }

    if (file->node->type == VFS_NODE_DIR)
    {
        return -EISDIR;
    }

    ramfs_file_data_t *fd = (ramfs_file_data_t *)file->node->priv;
    if (!fd)
    {
        return -EIO;
    }

    /* 追加模式：移到末尾 */
    if (file->flags & O_APPEND)
    {
        file->pos = (off_t)fd->size;
    }

    /* 计算需要的容量 */
    size_t need = (size_t)file->pos + len;

    if (need > fd->capacity)
    {
        /* 扩展缓冲区：翻倍策略减少重分配次数 */
        size_t new_cap = fd->capacity;
        if (new_cap == 0) new_cap = RAMFS_BLOCK_SIZE;
        while (new_cap < need)
        {
            new_cap *= 2; /* 翻倍扩容，大文件减少分配次数 */
        }

        uint8_t *new_data = kmem_alloc(new_cap);
        if (!new_data)
        {
            return -ENOMEM;
        }

        /* 复制旧数据 */
        if (fd->data && fd->size > 0)
        {
            memcpy(new_data, fd->data, fd->size);
            kmem_free(fd->data);
        }

        fd->data = new_data;
        fd->capacity = new_cap;
    }

    /* 写入数据 */
    memcpy(fd->data + file->pos, buf, len);
    file->pos += (off_t)len;

    /* 更新文件大小 */
    if ((size_t)file->pos > fd->size)
    {
        fd->size = (size_t)file->pos;
    }

    return (ssize_t)len;
}

static off_t ramfs_lseek(void *fs_priv, vfs_file_t *file, off_t offset, int whence)
{
    (void)fs_priv;

    if (!file || !file->node)
    {
        return (off_t)-EINVAL;
    }

    if (file->node->type == VFS_NODE_DIR)
    {
        return (off_t)-EISDIR;
    }

    ramfs_file_data_t *fd = (ramfs_file_data_t *)file->node->priv;
    if (!fd)
    {
        return (off_t)-EIO;
    }

    off_t new_pos;

    switch (whence)
    {
    case 0: /* SEEK_SET */
        new_pos = offset;
        break;
    case 1: /* SEEK_CUR */
        new_pos = file->pos + offset;
        break;
    case 2: /* SEEK_END */
        new_pos = (off_t)fd->size + offset;
        break;
    default:
        return (off_t)-EINVAL;
    }

    if (new_pos < 0)
    {
        return (off_t)-EINVAL;
    }

    file->pos = new_pos;
    return file->pos;
}

static int ramfs_ioctl(void *fs_priv, vfs_file_t *file, int cmd, void *arg)
{
    (void)fs_priv; (void)file; (void)cmd; (void)arg;
    return -ENOTTY;
}

static int ramfs_stat(void *fs_priv, vfs_node_t *node, struct stat *buf)
{
    (void)fs_priv;

    if (!node || !buf)
    {
        return -EINVAL;
    }

    memset(buf, 0, sizeof(struct stat));
    buf->st_nlink = 1;
    buf->st_blksize = RAMFS_BLOCK_SIZE;

    if (node->type == VFS_NODE_DIR)
    {
        buf->st_mode = S_IFDIR | 0755;
        buf->st_size = 0;
    }
    else
    {
        buf->st_mode = S_IFREG | 0644;
        ramfs_file_data_t *fd = (ramfs_file_data_t *)node->priv;
        if (fd)
        {
            buf->st_size = (uint32_t)fd->size;
            buf->st_blocks = (fd->size + RAMFS_BLOCK_SIZE - 1) / RAMFS_BLOCK_SIZE;
        }
    }

    return 0;
}

static int ramfs_readdir(void *fs_priv, vfs_file_t *file, vfs_dirent_t *dirent)
{
    (void)fs_priv;

    if (!file || !dirent || !file->node)
    {
        return -EINVAL;
    }

    if (file->node->type != VFS_NODE_DIR)
    {
        return -ENOTDIR;
    }

    ramfs_dir_data_t *dir = (ramfs_dir_data_t *)file->node->priv;
    ramfs_dir_cursor_t *cursor = (ramfs_dir_cursor_t *)file->priv;

    if (!dir || !cursor)
    {
        return -EIO;
    }

    /* 检查是否还有更多子节点 */
    if (cursor->next == &dir->children || slist_is_empty(&dir->children))
    {
        return -ENOENT; /* 遍历结束 */
    }

    vfs_node_t *child = slist_entry(cursor->next, vfs_node_t, node);

    strncpy(dirent->name, child->name ? child->name : "", VFS_NAME_MAX - 1);
    dirent->name[VFS_NAME_MAX - 1] = '\0';
    dirent->type = child->type;
    dirent->size = 0;

    if (child->type == VFS_NODE_FILE)
    {
        ramfs_file_data_t *fd = (ramfs_file_data_t *)child->priv;
        if (fd)
        {
            dirent->size = fd->size;
        }
    }

    /* 前进游标 */
    cursor->next = cursor->next->next;

    return 0;
}

static vfs_node_t *ramfs_lookup(void *fs_priv, vfs_node_t *parent, const char *name)
{
    (void)fs_priv;

    if (!parent || !name)
    {
        return NULL;
    }

    if (parent->type != VFS_NODE_DIR)
    {
        return NULL;
    }

    vfs_node_t *child = ramfs_find_child(parent, name);
    if (child)
    {
        vfs_node_ref_inc(child);
    }

    return child;
}

static void ramfs_release_node(void *fs_priv, vfs_node_t *node)
{
    (void)fs_priv;

    if (!node) return;

    /* 从父目录链表中移除自身（关键：防止悬空指针） */
    slist_del(&node->node);

    /* 释放私有数据 */
    if (node->type == VFS_NODE_FILE && node->priv)
    {
        ramfs_file_data_t *fd = (ramfs_file_data_t *)node->priv;
        if (fd->data)
        {
            kmem_free(fd->data);
        }
        kmem_free(fd);
    }
    else if (node->type == VFS_NODE_DIR && node->priv)
    {
        /* 目录释放时，迭代释放所有子节点（避免深层嵌套栈溢出） */
        ramfs_dir_data_t *dir = (ramfs_dir_data_t *)node->priv;

        while (!slist_is_empty(&dir->children))
        {
            slist_head_t *first = slist_first(&dir->children);
            vfs_node_t *child = slist_entry(first, vfs_node_t, node);
            slist_del(&child->node);

            /* 如果子节点也是目录，将其子节点移到当前目录下再处理 */
            if (child->type == VFS_NODE_DIR && child->priv)
            {
                ramfs_dir_data_t *child_dir = (ramfs_dir_data_t *)child->priv;
                /* 将孙子节点拼接到当前链表中 */
                if (!slist_is_empty(&child_dir->children))
                {
                    slist_head_t *child_first = child_dir->children.next;
                    slist_head_t *child_last = child_dir->children.prev;
                    slist_head_t *head = &dir->children;

                    child_last->next = head;
                    child_first->prev = head->prev;
                    head->prev->next = child_first;
                    head->prev = child_last;
                    slist_init(&child_dir->children);
                }
                kmem_free(child_dir);
            }
            else if (child->type == VFS_NODE_FILE && child->priv)
            {
                ramfs_file_data_t *fd = (ramfs_file_data_t *)child->priv;
                if (fd->data) kmem_free(fd->data);
                kmem_free(fd);
            }

            if (child->name) kmem_free((void *)child->name);
            kmem_free(child);
        }

        kmem_free(dir);
    }

    /* 释放动态分配的名称（ramfs 节点名称一律 kmem_alloc） */
    if (node->name)
    {
        kmem_free((void *)node->name);
    }

    kmem_free(node);
}

/* 创建一个新节点的辅助函数 */
static vfs_node_t *ramfs_create_node(const char *name, int type)
{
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

    vfs_node_init(node, name_copy, type);

    /* 创建私有数据 */
    if (type == VFS_NODE_DIR)
    {
        ramfs_dir_data_t *dir = kmem_alloc(sizeof(ramfs_dir_data_t));
        if (!dir)
        {
            kmem_free(name_copy);
            kmem_free(node);
            return NULL;
        }
        slist_init(&dir->children);
        node->priv = dir;
    }
    else
    {
        ramfs_file_data_t *fd = kmem_alloc(sizeof(ramfs_file_data_t));
        if (!fd)
        {
            kmem_free(name_copy);
            kmem_free(node);
            return NULL;
        }
        memset(fd, 0, sizeof(ramfs_file_data_t));
        node->priv = fd;
    }

    return node;
}

static int ramfs_mkdir(void *fs_priv, vfs_node_t *parent, const char *name)
{
    (void)fs_priv;

    if (!parent || !name)
    {
        return -EINVAL;
    }

    if (parent->type != VFS_NODE_DIR)
    {
        return -ENOTDIR;
    }

    /* 检查是否已存在 */
    if (ramfs_find_child(parent, name))
    {
        return -EEXIST;
    }

    /* 允许只读文件系统下创建：ramfs 总是可读写 */
    /* 创建目录节点 */
    vfs_node_t *node = ramfs_create_node(name, VFS_NODE_DIR);
    if (!node)
    {
        return -ENOMEM;
    }

    node->ops = parent->ops;
    node->fs_priv = parent->fs_priv;

    /* 加入父目录 */
    ramfs_dir_data_t *dir = (ramfs_dir_data_t *)parent->priv;
    slist_add_append(&dir->children, &node->node);

    /* 父目录持有引用 */
    vfs_node_ref_inc(node);

    return 0;
}

static int ramfs_rmdir(void *fs_priv, vfs_node_t *parent, const char *name)
{
    (void)fs_priv;

    if (!parent || !name)
    {
        return -EINVAL;
    }

    if (parent->type != VFS_NODE_DIR)
    {
        return -ENOTDIR;
    }

    vfs_node_t *child = ramfs_find_child(parent, name);
    if (!child)
    {
        return -ENOENT;
    }

    if (child->type != VFS_NODE_DIR)
    {
        return -ENOTDIR;
    }

    /* 目录必须为空 */
    if (!ramfs_dir_is_empty(child))
    {
        return -ENOTEMPTY;
    }

    /* 从父目录删除 */
    slist_del(&child->node);
    vfs_node_ref_dec(child);  /* 释放父目录的引用 (ref: 2→1) */
    vfs_node_ref_dec(child);  /* 释放初始引用 (ref: 1→0 → ramfs_release_node) */

    return 0;
}

static int ramfs_unlink(void *fs_priv, vfs_node_t *parent, const char *name)
{
    (void)fs_priv;

    if (!parent || !name)
    {
        return -EINVAL;
    }

    if (parent->type != VFS_NODE_DIR)
    {
        return -ENOTDIR;
    }

    vfs_node_t *child = ramfs_find_child(parent, name);
    if (!child)
    {
        return -ENOENT;
    }

    if (child->type == VFS_NODE_DIR)
    {
        return -EISDIR;
    }

    /* 从父目录删除 */
    slist_del(&child->node);
    vfs_node_ref_dec(child);

    return 0;
}

static int ramfs_rename(void *fs_priv, vfs_node_t *old_parent, const char *old_name,
                        vfs_node_t *new_parent, const char *new_name)
{
    (void)fs_priv;

    if (!old_parent || !new_parent || !old_name || !new_name)
    {
        return -EINVAL;
    }

    /* 查找要重命名的节点 */
    vfs_node_t *child = ramfs_find_child(old_parent, old_name);
    if (!child)
    {
        return -ENOENT;
    }

    /* 检查新名称是否已存在 */
    vfs_node_t *exist = ramfs_find_child(new_parent, new_name);
    if (exist)
    {
        /* 如果目标存在且为文件，先删除 */
        if (exist->type != VFS_NODE_DIR)
        {
            slist_del(&exist->node);
            vfs_node_ref_dec(exist);
        }
        else
        {
            /* 不能覆盖目录 */
            return -EEXIST;
        }
    }

    /* 从旧位置移除 */
    slist_del(&child->node);

    /* 更新名称 */
    size_t name_len = strlen(new_name) + 1;
    char *name_copy = kmem_alloc(name_len);
    if (!name_copy)
    {
        /* 恢复旧位置 */
        ramfs_dir_data_t *old_dir = (ramfs_dir_data_t *)old_parent->priv;
        slist_add_append(&old_dir->children, &child->node);
        return -ENOMEM;
    }
    memcpy(name_copy, new_name, name_len);
    /* 释放旧名称 (之前 kmem_alloc 的) */
    if (child->name)
    {
        kmem_free((void *)child->name);
    }
    child->name = name_copy;

    /* 加入新位置 */
    ramfs_dir_data_t *new_dir = (ramfs_dir_data_t *)new_parent->priv;
    slist_add_append(&new_dir->children, &child->node);

    return 0;
}

/* 初始化根节点 */
static int ramfs_root_init(void *fs_priv, vfs_node_t *root)
{
    (void)fs_priv;

    ramfs_dir_data_t *dir = kmem_alloc(sizeof(ramfs_dir_data_t));
    if (!dir) return -ENOMEM;

    slist_init(&dir->children);
    root->priv = dir;
    return 0;
}

/* 创建新节点（O_CREAT 支持） */
static vfs_node_t *ramfs_create(void *fs_priv, vfs_node_t *parent, const char *name, int type)
{
    (void)fs_priv;

    if (!parent || !name || parent->type != VFS_NODE_DIR)
    {
        return NULL;
    }

    /* 检查重名 */
    if (ramfs_find_child(parent, name))
    {
        return NULL; /* 已存在 */
    }

    /* 创建节点 */
    vfs_node_t *node = ramfs_create_node(name, type);
    if (!node)
    {
        return NULL;
    }

    node->ops = parent->ops;
    node->fs_priv = parent->fs_priv;

    /* 加入父目录 */
    ramfs_dir_data_t *dir = (ramfs_dir_data_t *)parent->priv;
    slist_add_append(&dir->children, &node->node);

    /* 父目录持有引用，确保 close 后节点仍存活 */
    vfs_node_ref_inc(node);

    return node;
}

/* ================================================================
 * ramfs 文件系统操作接口
 * ================================================================ */

static int ramfs_truncate(void *fs_priv, vfs_node_t *node, off_t size)
{
    (void)fs_priv;

    if (!node || node->type != VFS_NODE_FILE)
    {
        return -EINVAL;
    }

    ramfs_file_data_t *fd = (ramfs_file_data_t *)node->priv;
    if (!fd)
    {
        return -EIO;
    }

    if ((size_t)size < fd->size)
    {
        /* 缩小：仅调整 size，不修改缓冲区 */
        fd->size = (size_t)size;
        return 0;
    }

    if ((size_t)size > (off_t)fd->capacity)
    {
        /* 扩容 */
        uint8_t *new_data = kmem_alloc((size_t)size);
        if (!new_data)
        {
            return -ENOMEM;
        }
        memcpy(new_data, fd->data, fd->size);
        if (fd->data)
        {
            kmem_free(fd->data);
        }
        fd->data     = new_data;
        fd->capacity = (size_t)size;
    }

    /* 扩展区域填零（POSIX 语义） */
    if ((size_t)size > fd->size)
    {
        memset(fd->data + fd->size, 0, (size_t)size - fd->size);
    }
    fd->size = (size_t)size;

    return 0;
}

static int ramfs_poll(void *fs_priv, vfs_file_t *file, int events)
{
    (void)fs_priv;

    if (!file || !file->node)
        return POLLERR;

    /* 目录不支持 poll */
    if (file->node->type == VFS_NODE_DIR)
        return POLLERR;

    /* 普通文件始终可读写 */
    return events & (POLLIN | POLLOUT);
}

static const vfs_fs_ops_t ramfs_ops = {
    .open         = ramfs_open,
    .close        = ramfs_close,
    .read         = ramfs_read,
    .write        = ramfs_write,
    .readdir      = ramfs_readdir,
    .lseek        = ramfs_lseek,
    .ioctl        = ramfs_ioctl,
    .poll         = ramfs_poll,
    .stat         = ramfs_stat,
    .mkdir        = ramfs_mkdir,
    .rmdir        = ramfs_rmdir,
    .unlink       = ramfs_unlink,
    .rename       = ramfs_rename,
    .lookup       = ramfs_lookup,
    .create       = ramfs_create,
    .root_init    = ramfs_root_init,
    .release_node = ramfs_release_node,
    .truncate     = ramfs_truncate,
};

/* ================================================================
 * ramfs 文件系统类型
 * ================================================================ */

static vfs_type_t ramfs_type = {
    .name = "ramfs",
    .ops  = &ramfs_ops,
};

/* ================================================================
 * 初始化
 * ================================================================ */

int ramfs_init(void)
{
    int ret;

    ret = vfs_register_fs_type(&ramfs_type);
    if (ret < 0)
    {
        return ret;
    }

    return 0;
}
