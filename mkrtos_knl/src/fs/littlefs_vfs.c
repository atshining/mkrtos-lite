/**
 * @file littlefs_vfs.c
 * @author ATShining (1358745329@qq.com)
 * @brief LittleFS VFS 适配层 — 将 littlefs 挂载为 VFS 文件系统
 * @version 0.2
 * @date 2026-06-15
 *
 * @copyright Copyright (c) 2026
 *
 * 基于 lfs_rambd (RAM 块设备) 实现 littlefs 到 VFS 的桥接。
 * 支持可插拔块设备后端、线程安全、固定路径缓冲区、资源卸载。
 *
 * 设计要点：
 * - fs_priv (mk_vfs_mount_t->priv) 指向 littlefs_fs_data_t，含 lfs_t/lfs_config 及缓冲区
 * - node->priv 指向 littlefs_node_priv_t，内含固定大小路径缓冲区（无堆碎片）
 * - file->priv 为 lfs_file_t*（普通文件）或 lfs_dir_t*（目录遍历）
 * - 路径相对于文件系统根目录（VFS 已剥离挂载前缀）
 */
#include <util.h>
#if IS_ENABLED(CONFIG_VFS_LITTLEFS)

#include <littlefs_vfs.h>
#include <lfs.h>
#include <lfs_rambd.h>
#include <blkdev.h>
#include <string.h>
#include <err.h>
#include <kmem.h>
#include <mutex.h>
#include <printk.h>

/* ================================================================
 * 默认配置 — 由 Kconfig 覆盖
 * ================================================================ */

#ifndef CONFIG_VFS_LITTLEFS_BLOCK_SIZE
#define CONFIG_VFS_LITTLEFS_BLOCK_SIZE  512
#endif
#ifndef CONFIG_VFS_LITTLEFS_BLOCK_COUNT
#define CONFIG_VFS_LITTLEFS_BLOCK_COUNT 128
#endif
#ifndef CONFIG_VFS_LITTLEFS_CACHE_SIZE
#define CONFIG_VFS_LITTLEFS_CACHE_SIZE  512
#endif

#define LFS_VFS_READ_SIZE       16
#define LFS_VFS_PROG_SIZE       16
#define LFS_VFS_LOOKAHEAD_SIZE  16
#define LFS_VFS_BLOCK_CYCLES    500

/**
 * @brief 节点私有数据 — 固定大小路径缓冲区，避免堆碎片
 *
 * 替代之前每次 mk_kmem_alloc 路径字符串的方式。
 * 每个节点分配一个此结构体，路径存储在固定数组中。
 */
typedef struct littlefs_node_priv
{
    char path[MK_LFS_VFS_PATH_MAX];  /* 完整路径，相对文件系统根 */
} littlefs_node_priv_t;

/**
 * @brief LittleFS 挂载点私有数据
 *
 * 包含 lfs 实例、块设备配置以及所有预分配缓冲区。
 * 通过 mk_vfs_mount_t->priv 访问，生命周期与挂载点一致。
 * 支持可插拔后端：外部可提供自定义的 lfs_config（含自有缓冲区），
 * 本结构体中的 buf_owned 标记哪些缓冲区由本模块管理。
 */
typedef struct littlefs_fs_data
{
    lfs_t lfs;                  /* LittleFS 文件系统实例 */
    struct lfs_config cfg;      /* LittleFS 配置（含块设备回调） */
    lfs_rambd_t rambd;          /* RAM 块设备状态（仅 RAM 后端使用） */
    struct lfs_rambd_config rambd_cfg; /* RAM 块设备配置（须持久化，不能栈上） */

    /* 缓冲区 — 可能为本模块分配或外部提供 */
    uint8_t *block_buf;         /* 块设备缓冲区 */
    uint8_t *read_buf;          /* 读缓存 */
    uint8_t *prog_buf;          /* 编程缓存 */
    uint8_t *lookahead_buf;     /* lookahead 缓冲区 */

    /* 所有权标记 — 卸载时仅释放本模块分配的缓冲区 */
    uint8_t buf_owned_block;       /* 块设备缓冲区 */
    uint8_t buf_owned_read;        /* 读缓存 */
    uint8_t buf_owned_prog;        /* 编程缓存 */
    uint8_t buf_owned_lookahead;   /* lookahead 缓冲区 */
    uint8_t buf_owned_rambd;       /* lfs_rambd 是否由本模块管理 */
    uint8_t fs_data_owned;         /* fs_data 本身由本模块管理 */

    /* 线程安全 */
#if IS_ENABLED(CONFIG_VFS_LITTLEFS_THREADSAFE)
    mk_mutex_t lock;               /* 保护 lfs 和 cfg 的互斥锁 */
#endif
} littlefs_fs_data_t;

/**
 * @brief 文件私有数据 — 包装 lfs_file_t，跟踪位置同步状态
 *
 * 避免每次 read/write 都调 lfs_file_seek。仅当 VFS 层通过 lseek
 * 修改了 file->pos 时才需要同步到 littlefs。
 */
typedef struct littlefs_file_priv
{
    lfs_file_t lf;          /* littlefs 文件句柄 */
    off_t synced_pos;       /* 上次同步到 littlefs 的位置 */
} littlefs_file_priv_t;

/* ================================================================
 * 线程安全回调（条件编译）
 * ================================================================ */

#if IS_ENABLED(CONFIG_VFS_LITTLEFS_THREADSAFE)

/*
 * LittleFS 线程安全回调。
 * lock() 返回 0 表示成功获取锁（互斥锁可能返回 -EAGAIN 等错误）。
 */
static int littlefs_lock(const struct lfs_config *c)
{
    littlefs_fs_data_t *fs = (littlefs_fs_data_t *)c->context;
    return mk_mutex_lock(&fs->lock);
}

static int littlefs_unlock(const struct lfs_config *c)
{
    littlefs_fs_data_t *fs = (littlefs_fs_data_t *)c->context;
    return mk_mutex_unlock(&fs->lock);
}

#endif /* CONFIG_VFS_LITTLEFS_THREADSAFE */

/* ================================================================
 * 辅助函数
 * ================================================================ */

/**
 * @brief 将 VFS 打开标志转换为 LittleFS 打开标志
 */
static int littlefs_vfs_to_lfs_flags(int vfs_flags)
{
    int lfs_flags = 0;

    int accmode = vfs_flags & O_ACCMODE;
    if (accmode == O_RDONLY)
    {
        lfs_flags = LFS_O_RDONLY;
    }
    else if (accmode == O_WRONLY)
    {
        lfs_flags = LFS_O_WRONLY;
    }
    else if (accmode == O_RDWR)
    {
        lfs_flags = LFS_O_RDWR;
    }
    else
    {
        mk_printk("littlefs: unknown access mode 0x%x, falling back to RDONLY\n",
               accmode);
        lfs_flags = LFS_O_RDONLY;
    }

    if (vfs_flags & O_CREAT)   lfs_flags |= LFS_O_CREAT;
    if (vfs_flags & O_EXCL)    lfs_flags |= LFS_O_EXCL;
    if (vfs_flags & O_TRUNC)   lfs_flags |= LFS_O_TRUNC;
    if (vfs_flags & O_APPEND)  lfs_flags |= LFS_O_APPEND;

    return lfs_flags;
}

/**
 * @brief 构建完整路径到固定大小缓冲区中
 *
 * @param dst         输出缓冲区（至少 MK_LFS_VFS_PATH_MAX 字节）
 * @param dst_size    缓冲区大小
 * @param parent_path 父节点路径（如 "/dir"），根目录为 "/"
 * @param name        子节点名称
 * @return int 0 成功，-ENAMETOOLONG 超出限制
 */
static int littlefs_build_path_to(char *dst, size_t dst_size,
                                  const char *parent_path, const char *name)
{
    size_t plen, nlen, total;

    if (!dst || !parent_path || !name)
    {
        return -EINVAL;
    }

    plen = strlen(parent_path);
    nlen = strlen(name);

    /* 计算所需空间：parent + "/" + name + '\0' */
    /* 根目录 "/" 时不需要额外 '/' */
    int need_sep = (plen > 0 && parent_path[plen - 1] != '/') ? 1 : 0;
    total = plen + nlen + need_sep + 1;

    if (total > dst_size)
    {
        return -ENAMETOOLONG;
    }

    memcpy(dst, parent_path, plen);
    if (need_sep)
    {
        dst[plen] = '/';
        memcpy(dst + plen + 1, name, nlen + 1); /* +1 拷贝 '\0' */
    }
    else
    {
        memcpy(dst + plen, name, nlen + 1);
    }

    return 0;
}

/**
 * @brief 从节点私有数据获取路径
 */
static inline const char *littlefs_node_path(mk_vfs_node_t *node)
{
    if (!node || !node->priv) return NULL;
    littlefs_node_priv_t *np = (littlefs_node_priv_t *)node->priv;
    return np->path;
}

/**
 * @brief LittleFS 文件类型 → VFS 节点类型
 */
static inline int littlefs_type_to_vfs(uint8_t lfs_type)
{
    return (lfs_type == LFS_TYPE_DIR) ? MK_VFS_NODE_DIR : MK_VFS_NODE_FILE;
}

/**
 * @brief 从 fs_priv 获取 lfs_t 指针
 */
static inline lfs_t *littlefs_get_lfs(void *fs_priv)
{
    littlefs_fs_data_t *fs = (littlefs_fs_data_t *)fs_priv;
    return &fs->lfs;
}

/* ================================================================
 * VFS 文件系统操作实现
 * ================================================================ */

/**
 * @brief 分配并初始化 mk_vfs_node_t（lookup/create 共用）
 *
 * 分配节点结构体、名称副本、littlefs_node_priv_t，
 * 并调用 mk_vfs_node_init 初始化。
 *
 * @param name      节点名（不含路径）
 * @param full_path 完整路径（相对文件系统根，写入 np->path）
 * @param type      VFS 节点类型
 * @param parent    父节点（用于继承 ops/fs_priv）
 * @return mk_vfs_node_t* 成功返回节点，失败返回 NULL
 */
static mk_vfs_node_t *littlefs_alloc_node(const char *name, const char *full_path,
                                        int type, mk_vfs_node_t *parent)
{
    if (!name || !full_path || !parent)
    {
        return NULL;
    }

    mk_vfs_node_t *node = mk_kmem_alloc(sizeof(mk_vfs_node_t));
    if (!node) return NULL;

    size_t name_len = strlen(name) + 1;
    char *name_copy = mk_kmem_alloc(name_len);
    if (!name_copy) { mk_kmem_free(node); return NULL; }
    memcpy(name_copy, name, name_len);

    littlefs_node_priv_t *np = mk_kmem_alloc(sizeof(littlefs_node_priv_t));
    if (!np) { mk_kmem_free(name_copy); mk_kmem_free(node); return NULL; }
    strncpy(np->path, full_path, MK_LFS_VFS_PATH_MAX - 1);
    np->path[MK_LFS_VFS_PATH_MAX - 1] = '\0';

    mk_vfs_node_init(node, name_copy, type);
    node->priv = np;
    node->ops = parent->ops;
    node->fs_priv = parent->fs_priv;

    return node;
}

/**
 * @brief 初始化根节点
 *
 * 分配 littlefs_node_priv_t 并将路径 "/" 写入其固定缓冲区。
 */
static int littlefs_root_init(void *fs_priv, mk_vfs_node_t *root)
{
    (void)fs_priv;

    if (!root)
    {
        return -EINVAL;
    }

    littlefs_node_priv_t *np = mk_kmem_alloc(sizeof(littlefs_node_priv_t));
    if (!np)
    {
        return -ENOMEM;
    }

    strncpy(np->path, "/", MK_LFS_VFS_PATH_MAX - 1);
    np->path[MK_LFS_VFS_PATH_MAX - 1] = '\0';
    root->priv = np;

    return 0;
}

/**
 * @brief 按名称查找子节点
 *
 * 在父节点路径缓冲区中构建子节点完整路径，
 * 调用 lfs_stat 确认存在性，然后创建 mk_vfs_node_t。
 */
static mk_vfs_node_t *littlefs_lookup(void *fs_priv, mk_vfs_node_t *parent,
                                   const char *name)
{
    if (!fs_priv || !parent || !name || !parent->priv)
    {
        return NULL;
    }

    if (parent->type != MK_VFS_NODE_DIR)
    {
        return NULL;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);
    struct lfs_info info;

    /* 在栈上构建临时完整路径 */
    char full_path[MK_LFS_VFS_PATH_MAX];
    int ret = littlefs_build_path_to(full_path, sizeof(full_path),
                                     littlefs_node_path(parent), name);
    if (ret < 0)
    {
        if (ret == -ENAMETOOLONG)
            mk_printk("littlefs: lookup path too long: parent=%s, name=%s\n",
                   littlefs_node_path(parent), name);
        return NULL;
    }

    ret = lfs_stat(lfs, full_path, &info);
    if (ret < 0)
    {
        return NULL;
    }

    /* 创建 VFS 节点（公共辅助函数） */
    return littlefs_alloc_node(name, full_path,
                               littlefs_type_to_vfs(info.type), parent);
}

/**
 * @brief 释放节点
 *
 * 释放 littlefs_node_priv_t（含固定路径缓冲区）、名称和节点本身。
 */
static void littlefs_release_node(void *fs_priv, mk_vfs_node_t *node)
{
    (void)fs_priv;

    if (!node)
    {
        return;
    }

    if (node->priv)
    {
        mk_kmem_free(node->priv);
        node->priv = NULL;
    }

    if (node->name)
    {
        mk_kmem_free((void *)node->name);
    }

    mk_kmem_free(node);
}

/**
 * @brief 打开文件或目录
 */
static int littlefs_open(void *fs_priv, mk_vfs_node_t *node,
                         mk_vfs_file_t *file, int flags)
{
    if (!fs_priv || !node || !file || !node->priv)
    {
        return -EINVAL;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);
    const char *path = littlefs_node_path(node);

    if (node->type == MK_VFS_NODE_DIR)
    {
        lfs_dir_t *dir = mk_kmem_alloc(sizeof(lfs_dir_t));
        if (!dir)
        {
            return -ENOMEM;
        }

        int ret = lfs_dir_open(lfs, dir, path);
        if (ret < 0)
        {
            mk_kmem_free(dir);
            return ret;
        }

        file->priv = dir;
        file->pos = 0;
    }
    else
    {
        littlefs_file_priv_t *fp = mk_kmem_alloc(sizeof(*fp));
        if (!fp)
        {
            return -ENOMEM;
        }

        int lfs_flags = littlefs_vfs_to_lfs_flags(flags);
        int ret = lfs_file_open(lfs, &fp->lf, path, lfs_flags);
        if (ret < 0)
        {
            mk_kmem_free(fp);
            return ret;
        }

        file->priv = fp;
        fp->synced_pos = (off_t)lfs_file_tell(lfs, &fp->lf);
        file->pos = fp->synced_pos;
    }

    return 0;
}

/**
 * @brief 关闭文件或目录
 */
static int littlefs_close(void *fs_priv, mk_vfs_file_t *file)
{
    if (!fs_priv || !file)
    {
        return -EINVAL;
    }

    if (!file->priv)
    {
        return 0;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);
    int ret = 0;

    if (file->node && file->node->type == MK_VFS_NODE_DIR)
    {
        ret = lfs_dir_close(lfs, (lfs_dir_t *)file->priv);
    }
    else
    {
        littlefs_file_priv_t *fp = (littlefs_file_priv_t *)file->priv;
        ret = lfs_file_close(lfs, &fp->lf);
    }

    mk_kmem_free(file->priv);
    file->priv = NULL;

    return ret;
}

/**
 * @brief 读取文件内容
 */
static ssize_t littlefs_read(void *fs_priv, mk_vfs_file_t *file,
                             uint8_t *buf, size_t len)
{
    if (!fs_priv || !file || !buf || !file->node)
    {
        return -EINVAL;
    }

    if (file->node->type == MK_VFS_NODE_DIR)
    {
        return -EISDIR;
    }

    if (!file->priv)
    {
        return -EIO;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);
    littlefs_file_priv_t *fp = (littlefs_file_priv_t *)file->priv;

    /* 仅当 VFS 层通过 lseek 修改了位置时才同步到 littlefs */
    if (file->pos != fp->synced_pos)
    {
        lfs_soff_t seek_ret = lfs_file_seek(lfs, &fp->lf,
                                            (lfs_soff_t)file->pos,
                                            LFS_SEEK_SET);
        if (seek_ret < 0) return (ssize_t)seek_ret;
    }

    lfs_ssize_t ret = lfs_file_read(lfs, &fp->lf, buf, (lfs_size_t)len);
    if (ret >= 0)
    {
        fp->synced_pos = (off_t)lfs_file_tell(lfs, &fp->lf);
        file->pos = fp->synced_pos;
    }

    return (ssize_t)ret;
}

/**
 * @brief 写入文件内容
 */
static ssize_t littlefs_write(void *fs_priv, mk_vfs_file_t *file,
                              const uint8_t *buf, size_t len)
{
    if (!fs_priv || !file || !buf || !file->node)
    {
        return -EINVAL;
    }

    if (file->node->type == MK_VFS_NODE_DIR)
    {
        return -EISDIR;
    }

    if (!file->priv)
    {
        return -EIO;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);
    littlefs_file_priv_t *fp = (littlefs_file_priv_t *)file->priv;

    /* 追加模式：先移到末尾 */
    if (file->flags & O_APPEND)
    {
        lfs_soff_t size = lfs_file_size(lfs, &fp->lf);
        if (size < 0)
        {
            mk_printk("littlefs: lfs_file_size failed: %ld\n", (long)size);
            return (ssize_t)size;
        }
        file->pos = (off_t)size;
    }

    /* 仅当 VFS 层通过 lseek 修改了位置时才同步到 littlefs */
    if (file->pos != fp->synced_pos)
    {
        lfs_soff_t seek_ret = lfs_file_seek(lfs, &fp->lf,
                                            (lfs_soff_t)file->pos,
                                            LFS_SEEK_SET);
        if (seek_ret < 0) return (ssize_t)seek_ret;
    }

    lfs_ssize_t ret = lfs_file_write(lfs, &fp->lf, buf, (lfs_size_t)len);
    if (ret >= 0)
    {
        fp->synced_pos = (off_t)lfs_file_tell(lfs, &fp->lf);
        file->pos = fp->synced_pos;
    }

    return (ssize_t)ret;
}

/**
 * @brief 文件定位 — VFS/LFS SEEK_SET/CUR/END 值相同
 */
static off_t littlefs_lseek(void *fs_priv, mk_vfs_file_t *file,
                            off_t offset, int whence)
{
    if (!fs_priv || !file || !file->node)
    {
        return (off_t)-EINVAL;
    }

    if (file->node->type == MK_VFS_NODE_DIR)
    {
        return (off_t)-EISDIR;
    }

    if (!file->priv)
    {
        return (off_t)-EIO;
    }

    /* 校验 whence，lfs_file_seek 对无效 whence 不报错 */
    if (whence != 0 && whence != 1 && whence != 2)
    {
        return (off_t)-EINVAL;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);
    littlefs_file_priv_t *fp = (littlefs_file_priv_t *)file->priv;

    lfs_soff_t ret = lfs_file_seek(lfs, &fp->lf, (lfs_soff_t)offset, whence);
    if (ret < 0) return (off_t)ret;

    fp->synced_pos = (off_t)lfs_file_tell(lfs, &fp->lf);
    file->pos = fp->synced_pos;
    return file->pos;
}

/**
 * @brief ioctl — littlefs 不支持
 */
static int littlefs_ioctl(void *fs_priv, mk_vfs_file_t *file, int cmd, void *arg)
{
    (void)fs_priv;
    (void)file;
    (void)cmd;
    (void)arg;
    return -ENOTTY;
}

/**
 * @brief 获取文件/目录信息
 */
static int littlefs_stat(void *fs_priv, mk_vfs_node_t *node, struct stat *buf)
{
    if (!fs_priv || !node || !buf || !node->priv)
    {
        return -EINVAL;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);
    struct lfs_info info;
    littlefs_fs_data_t *fs = (littlefs_fs_data_t *)fs_priv;

    int ret = lfs_stat(lfs, littlefs_node_path(node), &info);
    if (ret < 0)
    {
        return ret;
    }

    memset(buf, 0, sizeof(struct stat));
    buf->st_ino   = 0;               /* VFS 无 inode 号，固定为 0 */
    buf->st_nlink = 1;
    buf->st_blksize = fs->cfg.block_size;

    if (info.type == LFS_TYPE_DIR)
    {
        buf->st_mode = S_IFDIR | 0755;
        buf->st_size = 0;
    }
    else
    {
        buf->st_mode = S_IFREG | 0644;
        buf->st_size = (uint32_t)info.size;
        if (fs->cfg.block_size > 0)
        {
            buf->st_blocks = (info.size + fs->cfg.block_size - 1) /
                             fs->cfg.block_size;
        }
    }

    return 0;
}

/**
 * @brief 读取目录项
 */
static int littlefs_readdir(void *fs_priv, mk_vfs_file_t *file,
                            mk_vfs_dirent_t *dirent)
{
    if (!fs_priv || !file || !dirent || !file->node)
    {
        return -EINVAL;
    }

    if (file->node->type != MK_VFS_NODE_DIR)
    {
        return -ENOTDIR;
    }

    if (!file->priv)
    {
        return -EIO;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);
    lfs_dir_t *dir = (lfs_dir_t *)file->priv;
    struct lfs_info info;

    int ret;
    /* 跳过 littlefs 返回的 "." 和 ".." 伪目录项 */
    do {
        ret = lfs_dir_read(lfs, dir, &info);
        if (ret <= 0)
        {
            return (ret == 0) ? -ENOENT : ret;
        }
    } while (strcmp(info.name, ".") == 0 || strcmp(info.name, "..") == 0);

    strncpy(dirent->name, info.name, MK_VFS_NAME_MAX - 1);
    dirent->name[MK_VFS_NAME_MAX - 1] = '\0';
    dirent->type = littlefs_type_to_vfs(info.type);
    dirent->size = (info.type == LFS_TYPE_REG) ? (size_t)info.size : 0;

    return 0;
}

/**
 * @brief 创建目录
 */
static int littlefs_mkdir(void *fs_priv, mk_vfs_node_t *parent, const char *name)
{
    if (!fs_priv || !parent || !name || !parent->priv)
    {
        return -EINVAL;
    }

    if (parent->type != MK_VFS_NODE_DIR)
    {
        return -ENOTDIR;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);

    char full_path[MK_LFS_VFS_PATH_MAX];
    int ret = littlefs_build_path_to(full_path, sizeof(full_path),
                                     littlefs_node_path(parent), name);
    if (ret < 0)
    {
        return ret;
    }

    return lfs_mkdir(lfs, full_path);
}

/**
 * @brief 通用删除操作（rmdir/unlink 共用）
 *
 * lfs_remove 可删除文件和目录，VFS 层负责在上层区分二者语义。
 */
static int littlefs_remove(void *fs_priv, mk_vfs_node_t *parent, const char *name)
{
    if (!fs_priv || !parent || !name || !parent->priv)
    {
        return -EINVAL;
    }

    if (parent->type != MK_VFS_NODE_DIR)
    {
        return -ENOTDIR;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);

    char full_path[MK_LFS_VFS_PATH_MAX];
    int ret = littlefs_build_path_to(full_path, sizeof(full_path),
                                     littlefs_node_path(parent), name);
    if (ret < 0)
    {
        return ret;
    }

    return lfs_remove(lfs, full_path);
}

/**
 * @brief 删除空目录
 */
static int littlefs_rmdir(void *fs_priv, mk_vfs_node_t *parent, const char *name)
{
    return littlefs_remove(fs_priv, parent, name);
}

/**
 * @brief 删除文件
 */
static int littlefs_unlink(void *fs_priv, mk_vfs_node_t *parent, const char *name)
{
    return littlefs_remove(fs_priv, parent, name);
}

/**
 * @brief 重命名/移动文件或目录
 */
static int littlefs_rename(void *fs_priv,
                           mk_vfs_node_t *old_parent, const char *old_name,
                           mk_vfs_node_t *new_parent, const char *new_name)
{
    if (!fs_priv || !old_parent || !new_parent || !old_name || !new_name)
    {
        return -EINVAL;
    }

    if (!old_parent->priv || !new_parent->priv)
    {
        return -EIO;
    }

    if (old_parent->type != MK_VFS_NODE_DIR ||
        new_parent->type != MK_VFS_NODE_DIR)
    {
        return -ENOTDIR;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);

    char old_path[MK_LFS_VFS_PATH_MAX];
    char new_path[MK_LFS_VFS_PATH_MAX];

    int ret = littlefs_build_path_to(old_path, sizeof(old_path),
                                     littlefs_node_path(old_parent), old_name);
    if (ret < 0) return ret;

    ret = littlefs_build_path_to(new_path, sizeof(new_path),
                                 littlefs_node_path(new_parent), new_name);
    if (ret < 0) return ret;

    return lfs_rename(lfs, old_path, new_path);
}

/**
 * @brief 创建新节点（O_CREAT 支持）
 */
static mk_vfs_node_t *littlefs_create(void *fs_priv, mk_vfs_node_t *parent,
                                   const char *name, int type)
{
    if (!fs_priv || !parent || !name || !parent->priv)
    {
        return NULL;
    }

    if (parent->type != MK_VFS_NODE_DIR)
    {
        return NULL;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);

    char full_path[MK_LFS_VFS_PATH_MAX];
    int ret = littlefs_build_path_to(full_path, sizeof(full_path),
                                     littlefs_node_path(parent), name);
    if (ret < 0)
    {
        if (ret == -ENAMETOOLONG)
            mk_printk("littlefs: create path too long: parent=%s, name=%s\n",
                   littlefs_node_path(parent), name);
        return NULL;
    }

    if (type == MK_VFS_NODE_DIR)
    {
        ret = lfs_mkdir(lfs, full_path);
        if (ret < 0)
        {
            mk_printk("littlefs: lfs_mkdir(%s) failed: %d\n", full_path, ret);
            return NULL;
        }
    }
    else
    {
        lfs_file_t tmp;
        ret = lfs_file_open(lfs, &tmp, full_path,
                            LFS_O_WRONLY | LFS_O_CREAT);
        if (ret < 0)
        {
            mk_printk("littlefs: lfs_file_open(%s) failed: %d\n", full_path, ret);
            return NULL;
        }
        lfs_file_close(lfs, &tmp);
    }

    /* 创建 VFS 节点（公共辅助函数） */
    return littlefs_alloc_node(name, full_path, type, parent);
}

/* ================================================================
 * littlefs 文件系统操作接口
 * ================================================================ */

static void *littlefs_mount_setup(const char *drv_name, int flags);
static int littlefs_format(void *fs_priv, const char *drv_name,
                           int argc, char *argv[]);

/**
 * @brief 截断文件 — 通过 lfs_file_truncate 实现
 */
static int littlefs_truncate(void *fs_priv, mk_vfs_node_t *node, off_t size)
{
    if (!fs_priv || !node || node->type != MK_VFS_NODE_FILE)
    {
        return -EINVAL;
    }

    lfs_t *lfs = littlefs_get_lfs(fs_priv);
    littlefs_node_priv_t *np = (littlefs_node_priv_t *)node->priv;
    lfs_file_t lf;
    int ret;

    ret = lfs_file_open(lfs, &lf, np->path, LFS_O_RDWR);
    if (ret < 0)
    {
        return ret;
    }

    ret = lfs_file_truncate(lfs, &lf, (lfs_size_t)size);
    lfs_file_close(lfs, &lf);

    return (ret < 0) ? ret : 0;
}

static int littlefs_poll(void *fs_priv, mk_vfs_file_t *file, int events)
{
    (void)fs_priv;

    if (!file || !file->node)
        return POLLERR;

    /* 目录不支持 poll */
    if (file->node->type == MK_VFS_NODE_DIR)
        return POLLERR;

    /* 普通文件始终可读写 */
    return events & (POLLIN | POLLOUT);
}

/**
 * @brief 同步文件数据和元数据到存储设备
 *
 * 调用 lfs_file_sync 将 littlefs 内部缓存中的数据 commit 到块设备，
 * 等效于 close 的持久化效果，但保持文件打开状态。
 * 目录不支持同步，返回 -EISDIR。
 */
static int littlefs_sync(void *fs_priv, mk_vfs_file_t *file)
{
    if (!fs_priv || !file || !file->node)
        return -EINVAL;

    if (file->node->type == MK_VFS_NODE_DIR)
        return -EISDIR;

    if (!file->priv)
        return -EIO;

    lfs_t *lfs = littlefs_get_lfs(fs_priv);
    littlefs_file_priv_t *fp = (littlefs_file_priv_t *)file->priv;

    return lfs_file_sync(lfs, &fp->lf);
}

static const mk_vfs_fs_ops_t littlefs_ops = {
    .open         = littlefs_open,
    .close        = littlefs_close,
    .read         = littlefs_read,
    .write        = littlefs_write,
    .readdir      = littlefs_readdir,
    .lseek        = littlefs_lseek,
    .ioctl        = littlefs_ioctl,
    .poll         = littlefs_poll,
    .sync         = littlefs_sync,
    .stat         = littlefs_stat,
    .mkdir        = littlefs_mkdir,
    .rmdir        = littlefs_rmdir,
    .unlink       = littlefs_unlink,
    .rename       = littlefs_rename,
    .lookup       = littlefs_lookup,
    .create       = littlefs_create,
    .root_init    = littlefs_root_init,
    .release_node = littlefs_release_node,
    .mount_setup  = littlefs_mount_setup,
    .format       = littlefs_format,
    .truncate     = littlefs_truncate,
};

static mk_vfs_type_t littlefs_type = {
    .name = "littlefs",
    .ops  = &littlefs_ops,
};

/* ================================================================
 * 挂载/卸载管理
 * ================================================================ */

/**
 * @brief 尝试挂载，失败时自动格式化后重试（mount_setup/mount_with_config 共用）
 *
 * @param lfs  LittleFS 文件系统实例（须已置零）
 * @param cfg  LittleFS 配置（须已包含块设备回调与缓冲区）
 * @return int 0 成功，负值失败
 */
static int littlefs_try_mount_or_format(lfs_t *lfs, struct lfs_config *cfg)
{
    int ret = lfs_mount(lfs, cfg);
    if (ret < 0)
    {
        mk_printk("littlefs: mount failed (%d), trying format...\n", ret);
        /* 失败的 lfs_mount 会修改 lfs_t 内部状态，
         * lfs_format 需要干净的 lfs 实例，否则会破坏堆内存 */
        memset(lfs, 0, sizeof(*lfs));
        ret = lfs_format(lfs, cfg);
        if (ret < 0)
        {
            mk_printk("littlefs: format failed: %d\n", ret);
            return ret;
        }
        ret = lfs_mount(lfs, cfg);
        if (ret < 0)
            mk_printk("littlefs: remount after format failed: %d\n", ret);
    }
    return ret;
}

/**
 * @brief 注册 littlefs 文件系统类型
 */
int mk_littlefs_init(void)
{
    return mk_vfs_register_fs_type(&littlefs_type);
}

/**
 * @brief 使用预配置的 lfs_config 挂载 littlefs（可插拔后端入口）
 *
 * 若设备未格式化，先尝试直接挂载；失败则格式化后重试。
 * 调用者可通过 fs_data 提供预分配的结构体（含外部管理的缓冲区），
 * 也可传 NULL 让本函数分配。
 *
 * @param path   挂载路径
 * @param cfg    预配置的 lfs_config（必须已填充块设备回调）
 * @param fs_data 可为 NULL（由本函数分配），或外部提供的结构体
 */
int mk_littlefs_mount_with_config(const char *path, struct lfs_config *cfg,
                               void *fs_data)
{
    int ret;
    littlefs_fs_data_t *fs;

    if (!path || !cfg)
    {
        return -EINVAL;
    }

    /* 确定 fs_data 归属 */
    if (fs_data)
    {
        fs = (littlefs_fs_data_t *)fs_data;
        /* 外部提供的 fs_data：清零所有权标记，避免 destroy_mount 误释放 */
        fs->buf_owned_block      = 0;
        fs->buf_owned_read       = 0;
        fs->buf_owned_prog       = 0;
        fs->buf_owned_lookahead  = 0;
        fs->buf_owned_rambd      = 0;
        fs->fs_data_owned        = 0;
    }
    else
    {
        fs = mk_kmem_alloc(sizeof(littlefs_fs_data_t));
        if (!fs) return -ENOMEM;
        memset(fs, 0, sizeof(littlefs_fs_data_t));
        fs->fs_data_owned = 1;
    }

    /* 复制/引用 config */
    memcpy(&fs->cfg, cfg, sizeof(struct lfs_config));

#if IS_ENABLED(CONFIG_VFS_LITTLEFS_THREADSAFE)
    /* 仅在调用者未提供 lock/unlock 时设置默认回调 */
    if (!fs->cfg.lock)
    {
        mk_mutex_init(&fs->lock);
        fs->cfg.lock   = littlefs_lock;
        fs->cfg.unlock = littlefs_unlock;
    }
#endif

    /* 尝试挂载（设备未格式化则自动格式化后重试） */
    ret = littlefs_try_mount_or_format(&fs->lfs, &fs->cfg);
    if (ret < 0) goto err_free_fs;

    /* 注册到 VFS */
    mk_vfs_type_t *type = mk_vfs_find_fs_type("littlefs");
    if (!type)
    {
        ret = -ENODEV;
        goto err_unmount;
    }

    ret = mk_vfs_mount(path, type, fs, 0);
    if (ret < 0) goto err_unmount;

    return 0;

err_unmount:
    lfs_unmount(&fs->lfs);
err_free_fs:
    if (fs->fs_data_owned) mk_kmem_free(fs);
    return ret;
}

/**
 * @brief 卸载 littlefs 并释放所有资源
 *
 * 从 VFS 卸载 → lfs_unmount → 销毁块设备 → 释放缓冲区。
 */
int mk_littlefs_destroy_mount(const char *path)
{
    if (!path) return -EINVAL;

    /* 获取挂载点信息 */
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    int ret = mk_vfs_lookup(path, &node, &mount);
    if (ret < 0) return ret;
    if (node) mk_vfs_node_ref_dec(node);
    if (!mount || !mount->priv) return -EINVAL;

    littlefs_fs_data_t *fs = (littlefs_fs_data_t *)mount->priv;

    /* 卸载 littlefs */
    lfs_unmount(&fs->lfs);

    /* 销毁 RAM 块设备 */
    if (fs->buf_owned_rambd)
    {
        lfs_rambd_destroy(&fs->cfg);
        fs->buf_owned_rambd = 0;
    }

    /* 释放块设备引用（必须先释放，不受后续 mk_vfs_umount 结果影响） */
    {
        mk_blkdev_t *fmt_bdev = (mk_blkdev_t *)fs->cfg.context;
        if (fmt_bdev) mk_blkdev_put(fmt_bdev);
    }

    /* 从 VFS 卸载 */
    ret = mk_vfs_umount(path);

    /* 释放缓冲区和 fs_data（无论 mk_vfs_umount 成功与否，lfs 已卸） */
    if (fs->buf_owned_lookahead) mk_kmem_free(fs->lookahead_buf);
    if (fs->buf_owned_prog)      mk_kmem_free(fs->prog_buf);
    if (fs->buf_owned_read)      mk_kmem_free(fs->read_buf);
    if (fs->buf_owned_block)     mk_kmem_free(fs->block_buf);
    if (fs->fs_data_owned)       mk_kmem_free(fs);

    return ret;
}

/* ================================================================
 * blkdev → lfs_config 桥接回调
 *
 * context 直接指向 mk_blkdev_t 指针。
 *
 * 锁策略：
 * - LFS_THREADSAFE 启用时：LittleFS 的 lock/unlock 回调持有 dev->lock，
 *   read/prog/erase/sync 回调直接调用裸 ops（避免双重加锁）。
 *   NOTE: 裸 ops 调用绕过 blkdev 统计/引用计数等中间层；若 blkdev
 *   未来添加钩子（如磨损均衡、调试跟踪），此处需同步更新。
 * - LFS_THREADSAFE 禁用时：read/prog/erase/sync 回调调用带锁的
 *   mk_blkdev_read/mk_blkdev_write 等接口（自给自足）。
 * ================================================================ */

#if IS_ENABLED(CONFIG_VFS_LITTLEFS_THREADSAFE)

/* === 线程安全版本：裸 ops 调用，由 lock/unlock 保护 === */

static int blkdev_lfs_read(const struct lfs_config *c, lfs_block_t block,
                           lfs_off_t off, void *buffer, lfs_size_t size)
{
    mk_blkdev_t *dev = (mk_blkdev_t *)c->context;
    return dev->ops->read(dev->priv, (uint32_t)block, (uint32_t)off,
                          buffer, (uint32_t)size);
}

static int blkdev_lfs_prog(const struct lfs_config *c, lfs_block_t block,
                           lfs_off_t off, const void *buffer, lfs_size_t size)
{
    mk_blkdev_t *dev = (mk_blkdev_t *)c->context;
    return dev->ops->write(dev->priv, (uint32_t)block, (uint32_t)off,
                           buffer, (uint32_t)size);
}

static int blkdev_lfs_erase(const struct lfs_config *c, lfs_block_t block)
{
    mk_blkdev_t *dev = (mk_blkdev_t *)c->context;
    return dev->ops->erase(dev->priv, (uint32_t)block);
}

static int blkdev_lfs_sync(const struct lfs_config *c)
{
    mk_blkdev_t *dev = (mk_blkdev_t *)c->context;
    return dev->ops->sync(dev->priv);
}

static int blkdev_lfs_lock(const struct lfs_config *c)
{
    mk_blkdev_t *dev = (mk_blkdev_t *)c->context;
    return mk_mutex_lock(&dev->lock);
}

static int blkdev_lfs_unlock(const struct lfs_config *c)
{
    mk_blkdev_t *dev = (mk_blkdev_t *)c->context;
    return mk_mutex_unlock(&dev->lock);
}

#else /* !CONFIG_VFS_LITTLEFS_THREADSAFE */

/* === 非线程安全版本：调用带锁的 blkdev_* 接口 === */

static int blkdev_lfs_read(const struct lfs_config *c, lfs_block_t block,
                           lfs_off_t off, void *buffer, lfs_size_t size)
{
    mk_blkdev_t *dev = (mk_blkdev_t *)c->context;
    return mk_blkdev_read(dev, (uint32_t)block, (uint32_t)off,
                       buffer, (uint32_t)size);
}

static int blkdev_lfs_prog(const struct lfs_config *c, lfs_block_t block,
                           lfs_off_t off, const void *buffer, lfs_size_t size)
{
    mk_blkdev_t *dev = (mk_blkdev_t *)c->context;
    return mk_blkdev_write(dev, (uint32_t)block, (uint32_t)off,
                        buffer, (uint32_t)size);
}

static int blkdev_lfs_erase(const struct lfs_config *c, lfs_block_t block)
{
    mk_blkdev_t *dev = (mk_blkdev_t *)c->context;
    return mk_blkdev_erase(dev, (uint32_t)block);
}

static int blkdev_lfs_sync(const struct lfs_config *c)
{
    mk_blkdev_t *dev = (mk_blkdev_t *)c->context;
    return mk_blkdev_sync(dev);
}

#endif /* CONFIG_VFS_LITTLEFS_THREADSAFE */

/* ================================================================
 * littlefs_mount_setup — VFS mount_setup 回调
 *
 * 根据 drv_name 查找 blkdev → 构建 lfs_config → lfs_mount。
 * 返回 fs_data 作为 mk_vfs_mount 的 priv，失败返回 NULL。
 * ================================================================ */

static void *littlefs_mount_setup(const char *drv_name, int flags)
{
    lfs_size_t block_size, block_count, cache_size;
    int ret;
    littlefs_fs_data_t *fs;
    mk_blkdev_t *bdev;

    (void)flags;

    if (!drv_name)
    {
        return NULL;
    }

    /* 1. 查找块设备 */
    bdev = mk_blkdev_find(drv_name);
    if (!bdev)
    {
        return NULL;
    }

    /* 2. 获取设备几何参数 */
    block_size  = bdev->block_size;
    block_count = bdev->block_count;

    cache_size  = CONFIG_VFS_LITTLEFS_CACHE_SIZE;
    if (cache_size == 0)
    {
        cache_size = 512;
    }

    /* 3. 分配 fs_data */
    fs = mk_kmem_alloc(sizeof(*fs));
    if (!fs)
    {
        mk_blkdev_put(bdev);
        return NULL;
    }
    memset(fs, 0, sizeof(*fs));
    fs->fs_data_owned = 1;

    /* 4. 分配缓冲区 */
    fs->read_buf      = mk_kmem_alloc(cache_size);
    fs->prog_buf      = mk_kmem_alloc(cache_size);
    fs->lookahead_buf = mk_kmem_alloc(LFS_VFS_LOOKAHEAD_SIZE);

    if (!fs->read_buf || !fs->prog_buf || !fs->lookahead_buf)
    {
        goto err_free;
    }
    fs->buf_owned_read      = 1;
    fs->buf_owned_prog      = 1;
    fs->buf_owned_lookahead = 1;

    /* 5. 构建 lfs_config，映射到 blkdev */
    struct lfs_config *cfg = &fs->cfg;
    memset(cfg, 0, sizeof(*cfg));

    cfg->context = bdev;  /* 直接传 blkdev 指针 */
    cfg->read    = blkdev_lfs_read;
    cfg->prog    = blkdev_lfs_prog;
    cfg->erase   = blkdev_lfs_erase;
    cfg->sync    = blkdev_lfs_sync;

    cfg->read_size      = LFS_VFS_READ_SIZE;
    cfg->prog_size      = LFS_VFS_PROG_SIZE;
    cfg->block_size     = block_size;
    cfg->block_count    = block_count;
    cfg->block_cycles   = LFS_VFS_BLOCK_CYCLES;
    cfg->cache_size     = cache_size;
    cfg->lookahead_size = LFS_VFS_LOOKAHEAD_SIZE;

    cfg->read_buffer      = fs->read_buf;
    cfg->prog_buffer      = fs->prog_buf;
    cfg->lookahead_buffer = fs->lookahead_buf;

#if IS_ENABLED(CONFIG_VFS_LITTLEFS_THREADSAFE)
    mk_mutex_init(&fs->lock);
    cfg->lock   = blkdev_lfs_lock;
    cfg->unlock = blkdev_lfs_unlock;
#endif

    /* 6. 挂载（设备未格式化则自动格式化后重试） */
    ret = littlefs_try_mount_or_format(&fs->lfs, &fs->cfg);
    if (ret < 0) goto err_free;

    return fs;

err_free:
    if (fs->lookahead_buf) mk_kmem_free(fs->lookahead_buf);
    if (fs->prog_buf)      mk_kmem_free(fs->prog_buf);
    if (fs->read_buf)      mk_kmem_free(fs->read_buf);
    mk_kmem_free(fs);
    mk_blkdev_put(bdev);
    return NULL;
}

/* ================================================================
 * littlefs_format — 格式化块设备为 littlefs
 *
 * 通过 VFS mk_vfs_fs_ops_t.format 回调调用。
 * 可使用 FS 专属选项：-b <block_size> -c <block_count> -s <cache_size>
 * ================================================================ */

static int littlefs_format(void *fs_priv, const char *drv_name,
                           int argc, char *argv[])
{
    mk_blkdev_t *bdev;
    struct lfs_config *cfg = NULL;
    lfs_t *lfs = NULL;
    uint8_t *read_buf = NULL, *prog_buf = NULL, *lookahead_buf = NULL;
    lfs_size_t block_size, block_count, cache_size;
    int ret = -1, i;

    (void)fs_priv;

    bdev = mk_blkdev_find(drv_name);
    if (!bdev) return -1;

    block_size  = bdev->block_size;
    block_count = bdev->block_count;
    cache_size  = CONFIG_VFS_LITTLEFS_CACHE_SIZE;
    if (cache_size == 0) cache_size = 512;

    for (i = 0; i < argc; i++)
    {
        if (strcmp(argv[i], "-b") == 0 && i + 1 < argc)
            block_size = (lfs_size_t)atoi(argv[++i]);
        else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc)
            block_count = (lfs_size_t)atoi(argv[++i]);
        else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc)
            cache_size = (lfs_size_t)atoi(argv[++i]);
    }

    if (block_size == 0)  block_size  = CONFIG_VFS_LITTLEFS_BLOCK_SIZE;
    if (block_count == 0) block_count = CONFIG_VFS_LITTLEFS_BLOCK_COUNT;

    read_buf      = mk_kmem_alloc(cache_size);
    prog_buf      = mk_kmem_alloc(cache_size);
    lookahead_buf = mk_kmem_alloc(LFS_VFS_LOOKAHEAD_SIZE);
    lfs           = mk_kmem_alloc(sizeof(*lfs));
    cfg           = mk_kmem_alloc(sizeof(*cfg));
    if (!read_buf || !prog_buf || !lookahead_buf || !lfs || !cfg)
    {
        ret = -1;
        goto cleanup;
    }

    memset(cfg, 0, sizeof(*cfg));
    cfg->context        = bdev;
    cfg->read           = blkdev_lfs_read;
    cfg->prog           = blkdev_lfs_prog;
    cfg->erase          = blkdev_lfs_erase;
    cfg->sync           = blkdev_lfs_sync;
    cfg->read_size      = LFS_VFS_READ_SIZE;
    cfg->prog_size      = LFS_VFS_PROG_SIZE;
    cfg->block_size     = block_size;
    cfg->block_count    = block_count;
    cfg->block_cycles   = LFS_VFS_BLOCK_CYCLES;
    cfg->cache_size     = cache_size;
    cfg->lookahead_size = LFS_VFS_LOOKAHEAD_SIZE;
    cfg->read_buffer    = read_buf;
    cfg->prog_buffer    = prog_buf;
    cfg->lookahead_buffer = lookahead_buf;

#if IS_ENABLED(CONFIG_VFS_LITTLEFS_THREADSAFE)
    cfg->lock   = blkdev_lfs_lock;
    cfg->unlock = blkdev_lfs_unlock;
#endif

    memset(lfs, 0, sizeof(*lfs));
    ret = lfs_format(lfs, cfg);

cleanup:
    if (read_buf)      mk_kmem_free(read_buf);
    if (prog_buf)      mk_kmem_free(prog_buf);
    if (lookahead_buf) mk_kmem_free(lookahead_buf);
    if (lfs)           mk_kmem_free(lfs);
    if (cfg)           mk_kmem_free(cfg);
    mk_blkdev_put(bdev);
    return ret;
}

#endif /* CONFIG_VFS_LITTLEFS */
