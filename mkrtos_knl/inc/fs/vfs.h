/**
 * @file vfs.h
 * @author ATShining (1358745329@qq.com)
 * @brief 虚拟文件系统 (VFS) 层 — 无 inode，基于路径解析
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <mutex.h>
#include <ref.h>
#include <fcntl.h>
#include <poll.h>

/* 基本文件类型 */
typedef mword_t off_t;
typedef mword_t ssize_t;

/* 前向声明 */
struct mk_vfs_node;
struct mk_vfs_file;
struct mk_vfs_mount;
struct mk_vfs_dirent;
struct stat;
struct mk_task;

/* ================================================================
 * 文件系统操作接口 (mk_vfs_fs_ops_t)
 * 每个文件系统类型实现一套
 * ================================================================ */

typedef struct mk_vfs_fs_ops
{
    int (*open)(void *fs_priv, struct mk_vfs_node *node, struct mk_vfs_file *file, int flags);
    int (*close)(void *fs_priv, struct mk_vfs_file *file);
    ssize_t (*read)(void *fs_priv, struct mk_vfs_file *file, uint8_t *buf, size_t len);
    ssize_t (*write)(void *fs_priv, struct mk_vfs_file *file, const uint8_t *buf, size_t len);
    int (*readdir)(void *fs_priv, struct mk_vfs_file *file, struct mk_vfs_dirent *dirent);
    off_t (*lseek)(void *fs_priv, struct mk_vfs_file *file, off_t offset, int whence);
    int (*ioctl)(void *fs_priv, struct mk_vfs_file *file, int cmd, void *arg);
    int (*poll)(void *fs_priv, struct mk_vfs_file *file, int events);
    int (*stat)(void *fs_priv, struct mk_vfs_node *node, struct stat *buf);
    int (*mkdir)(void *fs_priv, struct mk_vfs_node *parent, const char *name);
    int (*rmdir)(void *fs_priv, struct mk_vfs_node *parent, const char *name);
    int (*unlink)(void *fs_priv, struct mk_vfs_node *parent, const char *name);
    int (*rename)(void *fs_priv, struct mk_vfs_node *old_parent, const char *old_name,
                  struct mk_vfs_node *new_parent, const char *new_name);
    struct mk_vfs_node *(*lookup)(void *fs_priv, struct mk_vfs_node *parent, const char *name);
    struct mk_vfs_node *(*create)(void *fs_priv, struct mk_vfs_node *parent, const char *name, int type);
    int (*root_init)(void *fs_priv, struct mk_vfs_node *root);
    void (*release_node)(void *fs_priv, struct mk_vfs_node *node);
    void *(*mount_setup)(const char *drv_name, int flags);
    int (*format)(void *fs_priv, const char *drv_name,
                  int argc, char *argv[]);
    int (*truncate)(void *fs_priv, struct mk_vfs_node *node, off_t size);

    /**
     * @brief 同步文件数据和元数据到存储设备（可选）
     *
     * 若文件系统未实现此回调（NULL），mk_vfs_fsync 返回 0（静默成功）。
     * littlefs 通过 lfs_file_sync 实现，将缓存数据和元数据 commit 到
     * 块设备，等效于 close 的刷盘效果但保持文件打开。
     */
    int (*sync)(void *fs_priv, struct mk_vfs_file *file);
} mk_vfs_fs_ops_t;

/* ================================================================
 * 文件系统类型 (mk_vfs_type_t)
 * ================================================================ */

typedef struct mk_vfs_type
{
    mk_slist_head_t node;          /* 全局 fs_type 链表 */
    const char *name;           /* 如 "devfs", "ramfs" */
    const mk_vfs_fs_ops_t *ops;    /* 操作接口 */
} mk_vfs_type_t;

/* ================================================================
 * 节点类型
 * ================================================================ */

enum mk_vfs_node_type
{
    MK_VFS_NODE_FILE       = 0,   /* 普通文件 */
    MK_VFS_NODE_DIR        = 1,   /* 目录 */
    MK_VFS_NODE_CHARDEV    = 2,   /* 字符设备 */
    MK_VFS_NODE_BLKDEV     = 3,   /* 块设备 */
};

/* ================================================================
 * VFS 节点 (mk_vfs_node_t) — 无 inode，基于名称
 * ================================================================ */

typedef struct mk_vfs_node
{
    mk_slist_head_t node;          /* 兄弟节点链表 (ramfs 等使用) */
    const char *name;           /* 节点名称 (仅文件名，不含路径) */
    int type;                   /* vfs_node_type 枚举值 */
    void *priv;                 /* 文件系统私有数据 */
    const mk_vfs_fs_ops_t *ops;    /* 所属文件系统操作 */
    void *fs_priv;              /* 文件系统挂载私有数据 */
    mk_ref_counter_t ref;          /* 引用计数 */
    mk_mutex_t lock;               /* 节点锁 */
} mk_vfs_node_t;

/* ================================================================
 * VFS 文件对象 (mk_vfs_file_t) — 打开的文件
 * ================================================================ */

typedef struct mk_vfs_file
{
    mk_vfs_node_t *node;           /* 关联的节点 */
    int flags;                  /* 打开标志 */
    off_t pos;                  /* 当前读写位置 */
    void *priv;                 /* 文件系统私有数据 */
    mk_ref_counter_t ref;          /* 引用计数 */
    mk_mutex_t lock;               /* 文件锁 (轻量级，仅保护 pos 等字段) */
    struct mk_slist_head *poll_wq; /* poll() 等待队列指针，NULL = 始终就绪 */
} mk_vfs_file_t;

/* ================================================================
 * 挂载点 (mk_vfs_mount_t)
 * ================================================================ */

#define MK_VFS_MOUNT_PATH_MAX 64

#define MK_MS_RDONLY 1             /* 只读挂载 */

typedef struct mk_vfs_mount
{
    mk_slist_head_t node;          /* 全局挂载链表 */
    char path[MK_VFS_MOUNT_PATH_MAX]; /* 挂载路径 */
    mk_vfs_type_t *fs_type;        /* 文件系统类型 */
    mk_vfs_node_t *root;           /* 文件系统根节点 */
    void *priv;                 /* 文件系统私有数据 */
    int flags;                  /* 挂载标志 */
} mk_vfs_mount_t;

/* ================================================================
 * 目录项 (mk_vfs_dirent_t)
 * ================================================================ */

#define MK_VFS_NAME_MAX 52

typedef struct mk_vfs_dirent
{
    char name[MK_VFS_NAME_MAX];    /* 文件/目录名 */
    int type;                   /* 类型 */
    size_t size;                /* 文件大小 (目录为 0) */
} mk_vfs_dirent_t;

/* ================================================================
 * stat 结构体 (精简版，无 inode)
 * ================================================================ */

struct stat
{
    uint32_t st_dev;            /* 设备 ID */
    uint32_t st_ino;            /* inode 号 (固定为 0) */
    uint16_t st_mode;           /* 文件类型和权限 */
    uint16_t st_nlink;          /* 硬链接数 (始终为 1) */
    uint32_t st_size;           /* 文件大小 */
    uint32_t st_blksize;        /* 块大小 */
    uint32_t st_blocks;         /* 块数量 */
};

/* 文件类型掩码 */
#define S_IFMT   0170000
#define S_IFDIR  0040000
#define S_IFCHR  0020000
#define S_IFREG  0100000
#define S_IFBLK  0060000

/* ================================================================
 * 文件描述符表 (mk_vfs_fdtable_t)
 * ================================================================ */

#ifndef MK_VFS_FD_MAX
#define MK_VFS_FD_MAX 16
#endif

typedef struct mk_vfs_fdtable
{
    mk_vfs_file_t *fds[MK_VFS_FD_MAX]; /* fd -> 文件对象映射 */
    mk_mutex_t lock;                /* 并发保护 */
} mk_vfs_fdtable_t;

/* ================================================================
 * VFS 核心 API
 * ================================================================ */

/* 文件系统类型注册 */
int mk_vfs_register_fs_type(mk_vfs_type_t *type);
mk_vfs_type_t *mk_vfs_find_fs_type(const char *name);

/* 挂载/卸载 */
int mk_vfs_mount(const char *path, mk_vfs_type_t *fs_type, void *priv, int flags);
int mk_vfs_mount_ext(const char *path, const char *fs_name, const char *drv_name, int flags);
int mk_vfs_umount(const char *path);

/* 路径解析 */
int mk_vfs_lookup(const char *path, mk_vfs_node_t **node, mk_vfs_mount_t **mount);

/* 节点管理 */
void mk_vfs_node_init(mk_vfs_node_t *node, const char *name, int type);
void mk_vfs_node_ref_inc(mk_vfs_node_t *node);
void mk_vfs_node_ref_dec(mk_vfs_node_t *node);

/* 文件描述符表 */
int  mk_vfs_fd_alloc(mk_vfs_file_t *file);
int  mk_vfs_fd_alloc_in_task(struct mk_task *tk, mk_vfs_file_t *file);
void mk_vfs_fd_free(int fd);
void mk_vfs_fd_free_in_task(struct mk_task *tk, int fd);
mk_vfs_file_t *mk_vfs_fd_get(int fd);
mk_vfs_file_t *mk_vfs_fd_get_in_task(struct mk_task *tk, int fd);
int  mk_vfs_fd_alloc_at_in_task(struct mk_task *tk, mk_vfs_file_t *file, int target_fd);
int  vfs_fdtable_init(mk_vfs_fdtable_t *table);
void mk_vfs_fdtable_destroy(mk_vfs_fdtable_t *table);

/* 文件操作 (对应 syscall) */
int mk_vfs_open(const char *path, int flags);
int mk_vfs_open_for_task(struct mk_task *tk, const char *path, int flags);
int mk_vfs_close(int fd);
int mk_vfs_close_in_task(struct mk_task *tk, int fd);
int mk_vfs_dup2_in_task(struct mk_task *tk, int oldfd, int newfd);
ssize_t mk_vfs_read(int fd, uint8_t *buf, size_t len);
ssize_t mk_vfs_write(int fd, const uint8_t *buf, size_t len);
off_t mk_vfs_lseek(int fd, off_t offset, int whence);
int mk_vfs_ioctl(int fd, int cmd, void *arg);
int mk_vfs_poll(struct pollfd *fds, nfds_t nfds, int timeout_ms);
int mk_vfs_stat(const char *path, struct stat *buf);
int mk_vfs_fstat(int fd, struct stat *buf);
int mk_vfs_readdir(int fd, mk_vfs_dirent_t *dirent);
int mk_vfs_mkdir(const char *path);
int mk_vfs_rmdir(const char *path);
int mk_vfs_unlink(const char *path);
int mk_vfs_rename(const char *oldpath, const char *newpath);
int mk_vfs_truncate(const char *path, off_t size);
int mk_vfs_ftruncate(int fd, off_t size);
int mk_vfs_fsync(int fd);

/* 初始化 */
int mk_vfs_init(void);
