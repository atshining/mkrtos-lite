/**
 * @file vfs.c
 * @author ATShining (1358745329@qq.com)
 * @brief VFS 核心逻辑 — 路径解析、挂载管理、文件操作分发
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <vfs.h>
#include <string.h>
#include <err.h>
#include <kmem.h>
#include <thread.h>
#include <task.h>
#include <wait.h>
#include <time.h>

/* ================================================================
 * 全局状态
 * ================================================================ */

static mk_slist_head_t vfs_type_list = SLIST_HEAD_INIT(vfs_type_list);
static mk_slist_head_t vfs_mount_list = SLIST_HEAD_INIT(vfs_mount_list);
static mk_mutex_t vfs_type_lock;
static mk_mutex_t vfs_mount_lock;
static int vfs_initialized = 0;

/* ================================================================
 * 文件系统类型注册
 * ================================================================ */

int mk_vfs_register_fs_type(mk_vfs_type_t *type)
{

    if (!type || !type->name || !type->ops)
    {
        return -EINVAL;
    }

    mk_mutex_lock(&vfs_type_lock);

    /* 检查重名 */
    mk_vfs_type_t *exist;
    mk_slist_foreach(exist, &vfs_type_list, node)
    {
        if (exist->name && strcmp(exist->name, type->name) == 0)
        {
            mk_mutex_unlock(&vfs_type_lock);
            return -EEXIST;
        }
    }

    INIT_SLIST_HEAD(&type->node);
    mk_slist_add_append(&vfs_type_list, &type->node);
    mk_mutex_unlock(&vfs_type_lock);

    return 0;
}

mk_vfs_type_t *mk_vfs_find_fs_type(const char *name)
{
    mk_vfs_type_t *type;
    mk_vfs_type_t *found = NULL;

    if (!name)
    {
        return NULL;
    }

    mk_mutex_lock(&vfs_type_lock);
    mk_slist_foreach(type, &vfs_type_list, node)
    {
        if (type->name && strcmp(type->name, name) == 0)
        {
            found = type;
            break;
        }
    }
    mk_mutex_unlock(&vfs_type_lock);

    return found;
}

/* ================================================================
 * 节点管理
 * ================================================================ */

void mk_vfs_node_init(mk_vfs_node_t *node, const char *name, int type)
{
    if (!node) return;

    memset(node, 0, sizeof(mk_vfs_node_t));
    node->name = name;
    node->type = type;
    INIT_SLIST_HEAD(&node->node);
    mk_mutex_init(&node->lock);
    mk_ref_counter_init(&node->ref);
    mk_ref_counter_inc(&node->ref); /* 初始引用 */
}

void mk_vfs_node_ref_inc(mk_vfs_node_t *node)
{
    if (node)
    {
        mk_ref_counter_inc(&node->ref);
    }
}

void mk_vfs_node_ref_dec(mk_vfs_node_t *node)
{
    if (!node) return;

    mk_mutex_lock(&node->lock);
    int old = mk_ref_counter_dec(&node->ref);
    mk_mutex_unlock(&node->lock);

    /* 引用降为 0 则释放 */
    if (old == 1)
    {
        if (node->ops && node->ops->release_node)
        {
            node->ops->release_node(node->fs_priv, node);
        }
        else
        {
            mk_kmem_free(node);
        }
    }
}

/* ================================================================
 * 挂载/卸载
 * ================================================================ */

static int path_split_parent(const char *path, char *parent, size_t parent_size, const char **name);

int mk_vfs_mount(const char *path, mk_vfs_type_t *fs_type, void *priv, int flags)
{
    mk_vfs_mount_t *mount, *exist;

    if (!path || !fs_type || !fs_type->ops)
    {
        return -EINVAL;
    }

    if (strlen(path) >= MK_VFS_MOUNT_PATH_MAX)
    {
        return -ENAMETOOLONG;
    }

    mount = mk_kmem_alloc(sizeof(mk_vfs_mount_t));
    if (!mount)
    {
        return -ENOMEM;
    }

    memset(mount, 0, sizeof(mk_vfs_mount_t));
    strncpy(mount->path, path, MK_VFS_MOUNT_PATH_MAX - 1);
    mount->fs_type = fs_type;
    mount->priv = priv;
    mount->flags = flags;

    /* 创建文件系统根节点 */
    mount->root = mk_kmem_alloc(sizeof(mk_vfs_node_t));
    if (!mount->root)
    {
        mk_kmem_free(mount);
        return -ENOMEM;
    }

    /* 根节点名称须为堆分配，release_node 回调会释放它 */
    char *root_name = mk_kmem_alloc(2);
    if (!root_name)
    {
        mk_kmem_free(mount->root);
        mk_kmem_free(mount);
        return -ENOMEM;
    }
    memcpy(root_name, "/", 2);

    mk_vfs_node_init(mount->root, root_name, MK_VFS_NODE_DIR);
    mount->root->ops = fs_type->ops;
    mount->root->fs_priv = priv;

    /* 让文件系统初始化根节点的私有数据 */
    if (fs_type->ops->root_init)
    {
        int init_ret = fs_type->ops->root_init(priv, mount->root);
        if (init_ret < 0)
        {
            /* root_init 可能已分配 priv 数据，走 release_node 清理 */
            mk_vfs_node_ref_dec(mount->root);
            mk_kmem_free(mount);
            return init_ret;
        }
    }

    /* 非根挂载：确保目标目录在父文件系统中已存在。
     * 目录必须由外部通过 mk_vfs_mkdir 预创建，否则返回 -ENOENT。
     * 注意: 此检查必须在加 vfs_mount_lock 之前 (mk_vfs_lookup 内部会获取该锁)。 */
    if (strcmp(path, "/") != 0)
    {
        char parent_path[MK_VFS_MOUNT_PATH_MAX];
        const char *name;
        mk_vfs_node_t *parent = NULL;
        mk_vfs_mount_t *pmnt = NULL;
        mk_vfs_node_t *target = NULL;
        int check_ret;

        check_ret = path_split_parent(path, parent_path, sizeof(parent_path), &name);
        if (check_ret < 0)
        {
            mk_vfs_node_ref_dec(mount->root);
            mk_kmem_free(mount);
            return check_ret;
        }

        check_ret = mk_vfs_lookup(parent_path, &parent, &pmnt);
        if (check_ret < 0)
        {
            mk_vfs_node_ref_dec(mount->root);
            mk_kmem_free(mount);
            return check_ret;
        }

        /* 在父目录中查找目标 */
        if (!parent->ops || !parent->ops->lookup)
        {
            mk_vfs_node_ref_dec(parent);
            mk_vfs_node_ref_dec(mount->root);
            mk_kmem_free(mount);
            return -ENOSYS;
        }

        target = parent->ops->lookup(parent->fs_priv, parent, name);
        if (!target)
        {
            mk_vfs_node_ref_dec(parent);
            mk_vfs_node_ref_dec(mount->root);
            mk_kmem_free(mount);
            return -ENOENT;
        }

        if (target->type != MK_VFS_NODE_DIR)
        {
            mk_vfs_node_ref_dec(target);
            mk_vfs_node_ref_dec(parent);
            mk_vfs_node_ref_dec(mount->root);
            mk_kmem_free(mount);
            return -ENOTDIR;
        }

        mk_vfs_node_ref_dec(target);
        mk_vfs_node_ref_dec(parent);
    }

    mk_mutex_lock(&vfs_mount_lock);

    /* 检查挂载路径冲突 */
    mk_slist_foreach(exist, &vfs_mount_list, node)
    {
        if (strcmp(exist->path, mount->path) == 0)
        {
            mk_mutex_unlock(&vfs_mount_lock);
            mk_vfs_node_ref_dec(mount->root);
            mk_kmem_free(mount);
            return -EEXIST;
        }
    }

    INIT_SLIST_HEAD(&mount->node);
    mk_slist_add_append(&vfs_mount_list, &mount->node);
    mk_mutex_unlock(&vfs_mount_lock);

    return 0;
}

int mk_vfs_mount_ext(const char *path, const char *fs_name, const char *drv_name, int flags)
{
    mk_vfs_type_t *type = mk_vfs_find_fs_type(fs_name);
    if (!type) return -ENODEV;

    void *priv = NULL;
    if (type->ops && type->ops->mount_setup) {
        priv = type->ops->mount_setup(drv_name, flags);
        if (!priv) return -EIO;
    }

    return mk_vfs_mount(path, type, priv, flags);
}

int mk_vfs_umount(const char *path)
{
    mk_vfs_mount_t *mount;

    if (!path || path[0] == '\0')
    {
        return -EINVAL;
    }

    mk_mutex_lock(&vfs_mount_lock);
    mk_slist_foreach(mount, &vfs_mount_list, node)
    {
        if (strcmp(mount->path, path) == 0)
        {
            mk_slist_del(&mount->node);
            mk_mutex_unlock(&vfs_mount_lock);

            if (mount->root)
            {
                mk_vfs_node_ref_dec(mount->root);
            }
            mk_kmem_free(mount);
            return 0;
        }
    }
    mk_mutex_unlock(&vfs_mount_lock);

    return -ENOENT;
}

/* ================================================================
 * 路径解析辅助函数
 * ================================================================ */

/**
 * @brief 规范化路径：去除多余斜杠，解析 . 和 ..
 *
 * 例如 "//a//b/../c/./d/" -> "/a/c/d"
 * 例如 "/../../a" -> "/a"
 */
static int path_normalize(const char *src, char *dst, size_t dst_size)
{
    int depth = 0;
    char *comp_ptrs[MK_VFS_MOUNT_PATH_MAX / 2];
    size_t comp_lens[MK_VFS_MOUNT_PATH_MAX / 2];
    size_t i = 0;

    if (!src || !dst || dst_size == 0)
    {
        return -EINVAL;
    }

    if (src[0] == '\0')
    {
        dst[0] = '\0';
        return -EINVAL;
    }

    /* 跳过前导 '/' */
    while (src[i] == '/') i++;

    if (i == 0)
    {
        /* 相对路径：保留原样交给文件系统处理 */
        size_t len = strlen(src);
        if (len >= dst_size) len = dst_size - 1;
        memcpy(dst, src, len);
        dst[len] = '\0';
        return 0;
    }

    /* 解析路径分量（单次遍历，栈上存储指针到 src 内） */
    const char *p = src;
    while (*p)
    {
        while (*p == '/') p++;
        if (*p == '\0') break;

        const char *start = p;
        size_t clen = 0;
        while (*p && *p != '/' && clen < MK_VFS_NAME_MAX - 1)
        {
            clen++; p++;
        }
        if (clen == 0) continue;

        if (clen == 1 && start[0] == '.')
        {
            continue; /* "." 当前目录，跳过 */
        }
        else if (clen == 2 && start[0] == '.' && start[1] == '.')
        {
            if (depth > 0) depth--; /* ".." 父目录，弹出栈（但不越过根） */
        }
        else
        {
            if (depth < (int)(sizeof(comp_ptrs) / sizeof(comp_ptrs[0])))
            {
                comp_ptrs[depth] = (char *)start;
                comp_lens[depth] = clen;
                depth++;
            }
        }
    }

    /* 构建输出路径 */
    size_t j = 0;
    if (depth == 0)
    {
        /* 根路径 */
        dst[j++] = '/';
    }
    else
    {
        for (int k = 0; k < depth; k++)
        {
            if (j + comp_lens[k] + 1 >= dst_size) break;
            dst[j++] = '/';
            memcpy(dst + j, comp_ptrs[k], comp_lens[k]);
            j += comp_lens[k];
        }
    }
    dst[j] = '\0';
    return 0;
}

/**
 * @brief 找到路径的最长前缀匹配挂载点
 */
static mk_vfs_mount_t *vfs_find_mount_by_path(const char *path)
{
    mk_vfs_mount_t *mount, *best = NULL;
    size_t best_len = 0;

    mk_mutex_lock(&vfs_mount_lock);
    mk_slist_foreach(mount, &vfs_mount_list, node)
    {
        size_t mlen = strlen(mount->path);

        /* 挂载点匹配: path 必须以 mount->path 为前缀，且之后是 '/' 或 '\0'。
         * 根挂载点 "/" (mlen==1) 匹配所有以 '/' 开头的路径。 */
        if (strncmp(path, mount->path, mlen) == 0 &&
            (path[mlen] == '/' || path[mlen] == '\0' || mlen == 1))
        {
            if (mlen > best_len)
            {
                best_len = mlen;
                best = mount;
            }
        }
    }
    mk_mutex_unlock(&vfs_mount_lock);

    return best;
}

/**
 * @brief 路径解析
 *
 * 1. 找到最长前缀匹配的挂载点
 * 2. 从挂载点 root 开始，逐级调用 lookup 解析剩余路径
 *
 * @param path 完整路径
 * @param node 输出节点
 * @param mount 输出所属挂载点
 * @return int 0 成功，负值失败
 */
int mk_vfs_lookup(const char *path, mk_vfs_node_t **node, mk_vfs_mount_t **mount)
{
    char normalized[MK_VFS_MOUNT_PATH_MAX];
    mk_vfs_mount_t *mnt;
    const char *remain;
    mk_vfs_node_t *cur;
    char component[MK_VFS_NAME_MAX];
    int comp_len;
    int ret;

    if (!path || path[0] == '\0' || !node || !mount)
    {
        return -EINVAL;
    }

    *node = NULL;
    *mount = NULL;

    if (strlen(path) >= MK_VFS_MOUNT_PATH_MAX)
    {
        return -ENAMETOOLONG;
    }

    ret = path_normalize(path, normalized, sizeof(normalized));
    if (ret < 0)
    {
        return ret;
    }

    /* 1. 找到挂载点 */
    mnt = vfs_find_mount_by_path(normalized);
    if (!mnt)
    {
        return -ENOENT;
    }

    *mount = mnt;
    cur = mnt->root;
    mk_vfs_node_ref_inc(cur);

    /* 2. 获取剩余路径 */
    remain = normalized + strlen(mnt->path);
    if (*remain == '/') remain++;

    /* 3. 如果剩余路径为空，返回 root 节点 */
    if (*remain == '\0')
    {
        *node = cur;
        return 0;
    }

    /* 4. 逐级解析路径 */
    const char *p = remain;
    while (*p && cur)
    {
        /* 提取下一个路径分量 */
        comp_len = 0;
        while (*p && *p != '/' && comp_len < MK_VFS_NAME_MAX - 1)
        {
            component[comp_len++] = *p++;
        }
        component[comp_len] = '\0';
        if (*p == '/') p++;

        if (comp_len == 0)
        {
            break;
        }

        /* 检查当前节点是否是目录 */
        if (cur->type != MK_VFS_NODE_DIR)
        {
            mk_vfs_node_ref_dec(cur);
            return -ENOTDIR;
        }

        /* 调用文件系统的 lookup */
        if (!cur->ops || !cur->ops->lookup)
        {
            mk_vfs_node_ref_dec(cur);
            return -ENOSYS;
        }

        mk_vfs_node_t *next = cur->ops->lookup(cur->fs_priv, cur, component);
        mk_vfs_node_ref_dec(cur);
        cur = next;

        if (!cur)
        {
            return -ENOENT;
        }
    }

    *node = cur;
    return 0;
}


/* ================================================================
 * 路径工具函数
 * ================================================================ */

/**
 * @brief 从完整路径中分离出父目录路径和文件名
 * 例如 "/a/b/c.txt" -> parent="/a/b", name="c.txt"
 * 例如 "/file.txt" -> parent="/", name="file.txt"
 *
 * @return 0 成功，负值失败
 */
static int path_split_parent(const char *path, char *parent, size_t parent_size, const char **name)
{
    size_t len;
    char *slash = NULL;

    if (!path || !parent || !name)
    {
        return -EINVAL;
    }

    len = strlen(path);
    if (len == 0 || len >= parent_size)
    {
        return -EINVAL;
    }

    strncpy(parent, path, parent_size - 1);
    parent[parent_size - 1] = '\0';

    /* 找到最后一个 '/' */
    for (int i = (int)strlen(parent) - 1; i >= 0; i--)
    {
        if (parent[i] == '/')
        {
            slash = &parent[i];
            break;
        }
    }

    if (!slash)
    {
        return -EINVAL;
    }

    if (*(slash + 1) == '\0')
    {
        return -EINVAL; /* 路径以 / 结尾 */
    }

    if (slash == parent)
    {
        /* 父路径是根 "/"，文件名在 parent[1] 开始。
         * 先把文件名往右挪 2 字节，避免 parent[1]='\0' 覆盖首字符。 */
        size_t nlen = strlen(slash + 1);
        if (nlen + 2 >= parent_size)
            return -ENAMETOOLONG;
        memmove(parent + 2, slash + 1, nlen + 1);
        parent[0] = '/';
        parent[1] = '\0';   /* parent = "/" */
        *name = parent + 2; /* name 安全地指向 parent[2] */
    }
    else
    {
        *name = slash + 1;
        *slash = '\0';
    }

    return 0;
}

/* ================================================================
 * 文件操作
 * ================================================================ */

/**
 * @brief 打开文件的内部实现
 *
 * @param path  文件路径
 * @param flags 打开标志
 * @param tk    目标任务 (NULL 表示当前任务)
 * @return int  >=0 文件描述符，负值为错误码
 */
static int vfs_open_internal(const char *path, int flags, mk_task_t *tk)
{
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    mk_vfs_file_t *file;
    int ret, fd;

    if (!path || path[0] == '\0')
    {
        return -EINVAL;
    }

    /* 早期检查：无 task 上下文则拒绝，避免 O_CREAT 产生垃圾节点 */
    if (!tk)
    {
        if (!mk_thread_get_current() || !mk_thread_get_current()->tk)
        {
            return -EINVAL;
        }
        tk = mk_thread_get_current()->tk;
    }

    /* 1. 路径解析 */
    ret = mk_vfs_lookup(path, &node, &mount);

    /* O_EXCL: 文件已存在则失败 */
    if ((flags & O_EXCL) && (flags & O_CREAT) && ret == 0)
    {
        mk_vfs_node_ref_dec(node);
        return -EEXIST;
    }

    if (ret == -ENOENT && (flags & O_CREAT))
    {
        /* 文件不存在，需要创建 */
        char parent_path[MK_VFS_MOUNT_PATH_MAX];
        const char *name;
        mk_vfs_node_t *parent = NULL;
        mk_vfs_mount_t *pmnt = NULL;

        ret = path_split_parent(path, parent_path, sizeof(parent_path), &name);
        if (ret < 0)
        {
            return ret;
        }

        /* 查找父目录 */
        ret = mk_vfs_lookup(parent_path, &parent, &pmnt);
        if (ret < 0)
        {
            return ret;
        }

        if (parent->type != MK_VFS_NODE_DIR)
        {
            mk_vfs_node_ref_dec(parent);
            return -ENOTDIR;
        }

        /* 调用文件系统的 create 创建新节点 */
        if (!parent->ops || !parent->ops->create)
        {
            mk_vfs_node_ref_dec(parent);
            return -ENOSYS;
        }

        node = parent->ops->create(parent->fs_priv, parent, name, MK_VFS_NODE_FILE);
        mk_vfs_node_ref_dec(parent);

        if (!node)
        {
            return -ENOSPC;
        }

        mount = pmnt;
    }
    else if (ret < 0)
    {
        return ret;
    }

    /* 2. 创建文件对象 */
    file = mk_kmem_alloc(sizeof(mk_vfs_file_t));
    if (!file)
    {
        mk_vfs_node_ref_dec(node);
        return -ENOMEM;
    }

    memset(file, 0, sizeof(mk_vfs_file_t));
    file->node = node;
    file->flags = flags;
    file->pos = 0;
    mk_mutex_init(&file->lock);
    mk_ref_counter_init(&file->ref);
    mk_ref_counter_inc(&file->ref);

    /*
     * 3. 调用文件系统的 open
     *
     * O_EXCL / O_CREAT 是 VFS 层语义，已在上方处理完毕：
     *   - O_EXCL：若文件存在则返回 -EEXIST（已执行）
     *   - O_CREAT：若文件不存在则调用 create 回调（已执行）
     * 传给文件系统 open 时需剥离这两个标志，
     * 否则 littlefs 等 FS 的 lfs_file_open(LFS_O_EXCL) 会因
     * VFS 刚创建的文件已存在而返回 LFS_ERR_EXIST。
     */
    {
        int fs_open_flags = flags & ~(O_CREAT | O_EXCL);

        if (node->ops && node->ops->open)
        {
            ret = node->ops->open(node->fs_priv, node, file, fs_open_flags);
            if (ret < 0)
            {
                mk_vfs_node_ref_dec(node);
                mk_kmem_free(file);
                return ret;
            }
        }
    }

    /* 4. 分配文件描述符 */
    fd = mk_vfs_fd_alloc_in_task(tk, file);
    if (fd < 0)
    {
        if (node->ops && node->ops->close)
        {
            node->ops->close(node->fs_priv, file);
        }
        mk_vfs_node_ref_dec(node);
        mk_kmem_free(file);
        return fd;
    }

    return fd;
}

int mk_vfs_open(const char *path, int flags)
{
    return vfs_open_internal(path, flags, NULL);
}

/**
 * @brief 为指定任务打开文件（fd 分配到目标任务而非当前任务）
 *
 * 用于在创建用户任务时预打开 stdin/stdout/stderr。
 *
 * @param tk    目标任务
 * @param path  文件路径
 * @param flags 打开标志
 * @return int  >=0 文件描述符，负值为错误码
 */
int mk_vfs_open_for_task(struct mk_task *tk, const char *path, int flags)
{
    if (!tk)
    {
        return -EINVAL;
    }
    return vfs_open_internal(path, flags, (mk_task_t *)tk);
}

int mk_vfs_close(int fd)
{
    mk_thread_t *th = mk_thread_get_current();

    if (!th || !th->tk)
    {
        return -EINVAL;
    }

    return mk_vfs_close_in_task(th->tk, fd);
}

ssize_t mk_vfs_read(int fd, uint8_t *buf, size_t len)
{
    mk_vfs_file_t *file = mk_vfs_fd_get(fd);

    if (!file)
    {
        return -EBADF;
    }

    if (!buf)
    {
        return -EINVAL;
    }

    /* 检查读权限 */
    if ((file->flags & O_ACCMODE) == O_WRONLY)
    {
        return -EACCES;
    }

    if (!file->node || !file->node->ops || !file->node->ops->read)
    {
        return -ENOSYS;
    }

    mk_mutex_lock(&file->lock);
    ssize_t ret = file->node->ops->read(file->node->fs_priv, file, buf, len);
    mk_mutex_unlock(&file->lock);

    return ret;
}

ssize_t mk_vfs_write(int fd, const uint8_t *buf, size_t len)
{
    mk_vfs_file_t *file = mk_vfs_fd_get(fd);

    if (!file)
    {
        return -EBADF;
    }

    if (!buf)
    {
        return -EINVAL;
    }

    /* 检查写权限 */
    int accmode = file->flags & O_ACCMODE;
    if (accmode == O_RDONLY)
    {
        return -EACCES;
    }

    if (!file->node || !file->node->ops || !file->node->ops->write)
    {
        return -ENOSYS;
    }

    mk_mutex_lock(&file->lock);
    ssize_t ret = file->node->ops->write(file->node->fs_priv, file, buf, len);
    mk_mutex_unlock(&file->lock);

    return ret;
}

off_t mk_vfs_lseek(int fd, off_t offset, int whence)
{
    mk_vfs_file_t *file = mk_vfs_fd_get(fd);

    if (!file)
    {
        return (off_t)-EBADF;
    }

    if (!file->node || !file->node->ops || !file->node->ops->lseek)
    {
        return (off_t)-ENOSYS;
    }

    mk_mutex_lock(&file->lock);
    off_t ret = file->node->ops->lseek(file->node->fs_priv, file, offset, whence);
    mk_mutex_unlock(&file->lock);

    return ret;
}

int mk_vfs_ioctl(int fd, int cmd, void *arg)
{
    mk_vfs_file_t *file = mk_vfs_fd_get(fd);

    if (!file)
    {
        return -EBADF;
    }

    if (!file->node || !file->node->ops || !file->node->ops->ioctl)
    {
        return -ENOSYS;
    }

    return file->node->ops->ioctl(file->node->fs_priv, file, cmd, arg);
}

int mk_vfs_stat(const char *path, struct stat *buf)
{
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    int ret;

    if (!path || path[0] == '\0' || !buf)
    {
        return -EINVAL;
    }

    ret = mk_vfs_lookup(path, &node, &mount);
    if (ret < 0)
    {
        return ret;
    }

    if (!node->ops || !node->ops->stat)
    {
        mk_vfs_node_ref_dec(node);
        return -ENOSYS;
    }

    ret = node->ops->stat(node->fs_priv, node, buf);
    mk_vfs_node_ref_dec(node);

    return ret;
}

int mk_vfs_fstat(int fd, struct stat *buf)
{
    mk_vfs_file_t *file = mk_vfs_fd_get(fd);

    if (!file)
    {
        return -EBADF;
    }

    if (!buf)
    {
        return -EINVAL;
    }

    if (!file->node || !file->node->ops || !file->node->ops->stat)
    {
        return -ENOSYS;
    }

    return file->node->ops->stat(file->node->fs_priv, file->node, buf);
}

int mk_vfs_readdir(int fd, mk_vfs_dirent_t *dirent)
{
    mk_vfs_file_t *file = mk_vfs_fd_get(fd);

    if (!file)
    {
        return -EBADF;
    }

    if (!dirent)
    {
        return -EINVAL;
    }

    if (!file->node || !file->node->ops || !file->node->ops->readdir)
    {
        return -ENOSYS;
    }

    return file->node->ops->readdir(file->node->fs_priv, file, dirent);
}

int mk_vfs_mkdir(const char *path)
{
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    mk_vfs_node_t *parent = NULL;
    mk_vfs_mount_t *pmnt = NULL;
    char parent_path[MK_VFS_MOUNT_PATH_MAX];
    const char *name;
    int ret;

    if (!path || path[0] == '\0')
    {
        return -EINVAL;
    }

    /* 提取父目录路径和目录名 */
    ret = path_split_parent(path, parent_path, sizeof(parent_path), &name);
    if (ret < 0)
    {
        return ret;
    }

    /* 先检查目标是否已存在 */
    ret = mk_vfs_lookup(path, &node, &mount);
    if (ret == 0)
    {
        mk_vfs_node_ref_dec(node);
        return -EEXIST;
    }

    /* 查找父目录 */
    ret = mk_vfs_lookup(parent_path, &parent, &pmnt);
    if (ret < 0)
    {
        return ret;
    }

    if (parent->type != MK_VFS_NODE_DIR)
    {
        mk_vfs_node_ref_dec(parent);
        return -ENOTDIR;
    }

    if (!parent->ops || !parent->ops->mkdir)
    {
        mk_vfs_node_ref_dec(parent);
        return -ENOSYS;
    }

    ret = parent->ops->mkdir(parent->fs_priv, parent, name);
    mk_vfs_node_ref_dec(parent);

    return ret;
}

int mk_vfs_rmdir(const char *path)
{
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    mk_vfs_node_t *parent = NULL;
    mk_vfs_mount_t *pmnt = NULL;
    char parent_path[MK_VFS_MOUNT_PATH_MAX];
    const char *name;
    int ret;

    if (!path || path[0] == '\0')
    {
        return -EINVAL;
    }

    /* 不允许删除根目录 */
    if (strcmp(path, "/") == 0)
    {
        return -EBUSY;
    }

    /* 查找目标 */
    ret = mk_vfs_lookup(path, &node, &mount);
    if (ret < 0)
    {
        return ret;
    }

    if (node->type != MK_VFS_NODE_DIR)
    {
        mk_vfs_node_ref_dec(node);
        return -ENOTDIR;
    }

    /* 保护活跃挂载点：若 path 精确匹配某挂载点，禁止删除 */
    if (mount && strcmp(mount->path, path) == 0)
    {
        mk_vfs_node_ref_dec(node);
        return -EBUSY;
    }

    mk_vfs_node_ref_dec(node);

    /* 提取父目录路径和目录名 */
    ret = path_split_parent(path, parent_path, sizeof(parent_path), &name);
    if (ret < 0)
    {
        return ret;
    }

    /* 查找父目录 */
    ret = mk_vfs_lookup(parent_path, &parent, &pmnt);
    if (ret < 0)
    {
        return ret;
    }

    if (!parent->ops || !parent->ops->rmdir)
    {
        mk_vfs_node_ref_dec(parent);
        return -ENOSYS;
    }

    ret = parent->ops->rmdir(parent->fs_priv, parent, name);
    mk_vfs_node_ref_dec(parent);

    return ret;
}

int mk_vfs_unlink(const char *path)
{
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    mk_vfs_node_t *parent = NULL;
    mk_vfs_mount_t *pmnt = NULL;
    char parent_path[MK_VFS_MOUNT_PATH_MAX];
    const char *name;
    int ret;

    if (!path || path[0] == '\0')
    {
        return -EINVAL;
    }

    /* 查找目标 */
    ret = mk_vfs_lookup(path, &node, &mount);
    if (ret < 0)
    {
        return ret;
    }

    if (node->type == MK_VFS_NODE_DIR)
    {
        mk_vfs_node_ref_dec(node);
        return -EISDIR;
    }

    mk_vfs_node_ref_dec(node);

    /* 提取父目录路径和文件名 */
    ret = path_split_parent(path, parent_path, sizeof(parent_path), &name);
    if (ret < 0)
    {
        return ret;
    }

    /* 查找父目录 */
    ret = mk_vfs_lookup(parent_path, &parent, &pmnt);
    if (ret < 0)
    {
        return ret;
    }

    if (!parent->ops || !parent->ops->unlink)
    {
        mk_vfs_node_ref_dec(parent);
        return -ENOSYS;
    }

    ret = parent->ops->unlink(parent->fs_priv, parent, name);
    mk_vfs_node_ref_dec(parent);

    return ret;
}

int mk_vfs_rename(const char *oldpath, const char *newpath)
{
    mk_vfs_node_t *old_node = NULL, *new_parent = NULL;
    mk_vfs_mount_t *old_mount = NULL, *new_pmnt = NULL;
    mk_vfs_node_t *old_parent = NULL;
    mk_vfs_mount_t *old_pmnt = NULL;
    char old_parent_path[MK_VFS_MOUNT_PATH_MAX];
    char new_parent_path[MK_VFS_MOUNT_PATH_MAX];
    const char *old_name, *new_name;
    int ret;

    if (!oldpath || !newpath)
    {
        return -EINVAL;
    }

    /* 不允许跨文件系统 rename */
    /* 简化为: 通过 mk_vfs_lookup 检查是否在同一 mount */

    /* 查找旧文件 */
    ret = mk_vfs_lookup(oldpath, &old_node, &old_mount);
    if (ret < 0)
    {
        return ret;
    }

    /* 保护挂载点: oldpath 不能是活跃挂载点 */
    if (strcmp(old_mount->path, oldpath) == 0)
    {
        mk_vfs_node_ref_dec(old_node);
        return -EBUSY;
    }

    /* 保护挂载点: newpath 不能与已有挂载点路径冲突 */
    {
        mk_vfs_mount_t *mnt;
        mk_mutex_lock(&vfs_mount_lock);
        mk_slist_foreach(mnt, &vfs_mount_list, node)
        {
            if (strcmp(mnt->path, newpath) == 0)
            {
                mk_mutex_unlock(&vfs_mount_lock);
                mk_vfs_node_ref_dec(old_node);
                return -EBUSY;
            }
        }
        mk_mutex_unlock(&vfs_mount_lock);
    }

    mk_vfs_node_ref_dec(old_node);

    /* 提取旧路径和新路径的父目录 */
    ret = path_split_parent(oldpath, old_parent_path, sizeof(old_parent_path), &old_name);
    if (ret < 0)
    {
        return ret;
    }

    ret = mk_vfs_lookup(old_parent_path, &old_parent, &old_pmnt);
    if (ret < 0)
    {
        return ret;
    }

    ret = path_split_parent(newpath, new_parent_path, sizeof(new_parent_path), &new_name);
    if (ret < 0)
    {
        mk_vfs_node_ref_dec(old_parent);
        return ret;
    }

    ret = mk_vfs_lookup(new_parent_path, &new_parent, &new_pmnt);
    if (ret < 0)
    {
        mk_vfs_node_ref_dec(old_parent);
        return ret;
    }

    /* 检查是否同一挂载点 */
    if (old_pmnt != new_pmnt)
    {
        mk_vfs_node_ref_dec(old_parent);
        mk_vfs_node_ref_dec(new_parent);
        return -EXDEV;
    }

    /* 调用文件系统的 rename */
    if (!old_parent->ops || !old_parent->ops->rename)
    {
        mk_vfs_node_ref_dec(old_parent);
        mk_vfs_node_ref_dec(new_parent);
        return -ENOSYS;
    }

    ret = old_parent->ops->rename(old_parent->fs_priv,
                                   old_parent, old_name,
                                   new_parent, new_name);
    mk_vfs_node_ref_dec(old_parent);
    mk_vfs_node_ref_dec(new_parent);

    return ret;
}

/* ================================================================
 * truncate — 预分配文件大小
 * ================================================================ */

int mk_vfs_ftruncate(int fd, off_t size)
{
    mk_vfs_file_t *file = mk_vfs_fd_get(fd);
    if (!file || !file->node)
    {
        return -EBADF;
    }

    if (file->node->type == MK_VFS_NODE_DIR)
    {
        return -EISDIR;
    }

    if (!file->node->ops || !file->node->ops->truncate)
    {
        return -ENOSYS;
    }

    return file->node->ops->truncate(file->node->fs_priv, file->node, size);
}

int mk_vfs_fsync(int fd)
{
    mk_vfs_file_t *file = mk_vfs_fd_get(fd);

    if (!file || !file->node)
    {
        return -EBADF;
    }

    if (!file->node->ops)
    {
        return -ENOSYS;
    }

    /*
     * fsync 是可选的 — 若文件系统未实现则静默返回成功。
     * 对于 RAM 文件系统（ramfs/devfs），数据本就在 RAM 中，无需同步。
     */
    if (!file->node->ops->sync)
    {
        return 0;
    }

    mk_mutex_lock(&file->lock);
    int ret = file->node->ops->sync(file->node->fs_priv, file);
    mk_mutex_unlock(&file->lock);

    return ret;
}

int mk_vfs_truncate(const char *path, off_t size)
{
    mk_vfs_node_t *node;
    mk_vfs_mount_t *mount;
    int ret;

    if (!path || path[0] == '\0')
    {
        return -EINVAL;
    }

    ret = mk_vfs_lookup(path, &node, &mount);
    if (ret < 0)
    {
        return ret;
    }

    if (node->type == MK_VFS_NODE_DIR)
    {
        mk_vfs_node_ref_dec(node);
        return -EISDIR;
    }

    if (!node->ops || !node->ops->truncate)
    {
        mk_vfs_node_ref_dec(node);
        return -ENOSYS;
    }

    ret = node->ops->truncate(node->fs_priv, node, (off_t)size);
    mk_vfs_node_ref_dec(node);

    return ret;
}

/* ================================================================
 * poll — I/O 多路复用
 * ================================================================ */

/**
 * @brief I/O 多路复用 — 等待多个文件描述符就绪
 *
 * 使用 check-then-register 模式，通过 cpulock 保证
 * 就绪检查和等待队列注册之间的原子性。
 *
 * @param fds         pollfd 数组（用户态指针，内核直接访问）
 * @param nfds        数组元素个数
 * @param timeout_ms  超时毫秒: -1=永久, 0=非阻塞, >0=超时
 * @return >=0 就绪 fd 数量, <0 负 errno
 */
int mk_vfs_poll(struct pollfd *fds, nfds_t nfds, int timeout_ms)
{
    mk_thread_t *cur;
    mk_task_t *tk;
    mk_vfs_file_t *file;
    mk_vfs_node_t *node;
    int ready_count;
    uint64_t timeout_ns;
    int64_t ret;
    mword_t s;
    int i;

    /* 预解析数组 */
    mk_vfs_file_t *files[MK_VFS_FD_MAX];
    mk_poll_waiter_t waiters[MK_VFS_FD_MAX];

    if (!fds || nfds == 0)
        return -EINVAL;

    /* 防止栈数组越界：pollfd 数量不能超过 fd 表上限 */
    if (nfds > MK_VFS_FD_MAX)
        return -EINVAL;

    cur = mk_thread_get_current();
    tk = cur ? cur->tk : NULL;
    if (!tk)
        return -EINVAL;

    /* 转换超时: POSIX ms → ns */
    if (timeout_ms < 0)
        timeout_ns = MK_WAIT_FOREVER_NS;
    else if (timeout_ms == 0)
        timeout_ns = 0;
    else
        timeout_ns = MK_MS_TO_NS((uint64_t)timeout_ms);

    /* ================================================================
     * 预解析所有 fd → mk_vfs_file_t*
     *
     * 在整个 poll() 调用期间，fd 数组不会被其他线程修改
     * （fd 表是 task 私有的）。但文件对象可能被另一个线程
     * 的 close() 释放。为安全起见，我们直接使用 fd 表指针，
     * 在每次检查时通过 mk_vfs_fd_get() 获取最新状态。
     * ================================================================ */

    /*
     * Phase A + B: 在 cpulock 内原子完成 "检查 → 注册"
     * cpulock 禁用中断，防止 ISR 在检查和注册之间到达数据。
     */
    s = mk_cpulock_lock();

    /* Phase A: 检查所有 fd 的就绪状态 */
    ready_count = 0;
    for (i = 0; i < (int)nfds; i++)
    {
        fds[i].revents = 0;
        files[i] = NULL;

        if (fds[i].fd < 0)
            continue;

        file = mk_vfs_fd_get(fds[i].fd);
        if (!file)
        {
            fds[i].revents = POLLNVAL;
            ready_count++;
            continue;
        }

        files[i] = file;
        node = file->node;

        if (node && node->ops && node->ops->poll)
        {
            int revents = node->ops->poll(node->fs_priv, file, fds[i].events);
            fds[i].revents = (short)(revents & (fds[i].events | POLLERR | POLLHUP));
        }
        else
        {
            /* 文件系统未实现 poll: 默认始终可读写 */
            fds[i].revents = (short)(fds[i].events & (POLLIN | POLLOUT));
        }

        if (fds[i].revents)
            ready_count++;
    }

    /* 有 fd 就绪或非阻塞调用 → 立即返回 */
    if (ready_count > 0 || timeout_ns == 0)
    {
        mk_cpulock_set(s);
        return ready_count;
    }

    /* Phase B: 无 fd 就绪 → 注册到各设备的 poll_wq（仍在 cpulock 内） */
    for (i = 0; i < (int)nfds; i++)
    {
        /* 仅对有 poll_wq 的 fd 注册 waiter */
        if (fds[i].fd < 0 || !files[i] || !files[i]->poll_wq)
            continue;

        mk_slist_init(&waiters[i].node);
        waiters[i].thread = cur;
        mk_slist_add_append(files[i]->poll_wq, &waiters[i].node);
    }

    /*
     * 注意：此处不释放 cpulock！
     *
     * 若在调用 mk_schedule_timeout_ns 之前释放 cpulock，ISR 可能在
     * 线程标记为 MK_THREAD_SUSPEND 之前触发 mk_chardev_poll_notify()。
     * 此时 mk_thread_signal_wakeup() 会摘除 wait_node（wait_node 尚未
     * 加入等待队列，摘除为 no-op），但线程随后进入 SUSPEND 后无人再次
     * 唤醒，导致永久阻塞。
     *
     * 保持 cpulock 可防止 ISR 在此窗口内执行，确保原子性。
     * mk_schedule_timeout_ns 内部使用嵌套 cpulock（cpulock 支持嵌套），
     * 因此此处保持 cpulock 不会导致死锁。
     * mk_schedule_timeout_ns 返回时 cpulock 状态与此处一致（仍持有锁）。
     */

    /* ================================================================
     * Phase C: 阻塞等待
     *
     * mk_schedule_timeout_ns() 内部处理 cpulock 嵌套，设 SUSPEND 状态，
     * 调用 mk_thread_schedule() 切换到其他线程。
     *
     * 唤醒来源:
     *   - mk_chardev_poll_notify() → mk_thread_signal_wakeup() → 返回 -EINTR
     *   - 超时 → 返回 0
     *   - mk_thread_force_wakeup() → 返回 -ECANCELED
     *
     * 返回时 cpulock 仍由外层的 s 持有。
     * ================================================================ */
    ret = mk_schedule_timeout_ns(timeout_ns);

    /* Phase D: 清理 — 从所有 wait queue 中移除 waiter（cpulock 仍持有） */
    for (i = 0; i < (int)nfds; i++)
    {
        if (fds[i].fd < 0 || !files[i] || !files[i]->poll_wq)
            continue;

        /*
         * mk_slist_del() 对已在链表外的节点是安全的:
         * mk_chardev_poll_notify() 唤醒时已调用 mk_slist_del() + mk_slist_init()，
         * 节点自循环，mk_slist_del 操作无副作用。
         */
        mk_slist_del(&waiters[i].node);
    }

    /* Phase E: 重新检查所有 fd 的就绪状态（cpulock 仍持有） */
    ready_count = 0;
    for (i = 0; i < (int)nfds; i++)
    {
        fds[i].revents = 0;

        if (fds[i].fd < 0)
            continue;

        /* 重新获取 file 指针（可能已被关闭） */
        file = mk_vfs_fd_get(fds[i].fd);
        if (!file)
        {
            fds[i].revents = POLLNVAL;
            ready_count++;
            continue;
        }

        node = file->node;
        if (node && node->ops && node->ops->poll)
        {
            int revents = node->ops->poll(node->fs_priv, file, fds[i].events);
            fds[i].revents = (short)(revents & (fds[i].events | POLLERR | POLLHUP));
        }
        else
        {
            fds[i].revents = (short)(fds[i].events & (POLLIN | POLLOUT));
        }

        if (fds[i].revents)
            ready_count++;
    }

    mk_cpulock_set(s);

    /* 异常唤醒（信号/强制），但可能有 fd 就绪，优先返回就绪数 */
    if (ret < 0 && ready_count == 0)
        return (int)ret;

    return ready_count;
}

/* ================================================================
 * 初始化
 * ================================================================ */

int mk_vfs_init(void)
{
    if (vfs_initialized)
    {
        return 0;
    }

    mk_mutex_init(&vfs_type_lock);
    mk_mutex_init(&vfs_mount_lock);
    vfs_initialized = 1;

    return 0;
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_vfs_open);
MK_EXPORT_SYMBOL(mk_vfs_close);
MK_EXPORT_SYMBOL(mk_vfs_read);
MK_EXPORT_SYMBOL(mk_vfs_write);
MK_EXPORT_SYMBOL(mk_vfs_ioctl);
MK_EXPORT_SYMBOL(mk_vfs_mount);
MK_EXPORT_SYMBOL(mk_vfs_umount);
MK_EXPORT_SYMBOL(mk_vfs_mkdir);
MK_EXPORT_SYMBOL(mk_vfs_unlink);
MK_EXPORT_SYMBOL(mk_vfs_stat);
MK_EXPORT_SYMBOL(mk_vfs_register_fs_type);
MK_EXPORT_SYMBOL(mk_vfs_find_fs_type);
