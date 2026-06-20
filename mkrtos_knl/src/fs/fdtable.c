/**
 * @file fdtable.c
 * @author ATShining (1358745329@qq.com)
 * @brief 文件描述符表管理
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <util.h>

#if IS_ENABLED(CONFIG_VFS)
#include <vfs.h>
#include <thread.h>
#include <task.h>
#include <err.h>
#include <string.h>
#include <kmem.h>

/**
 * @brief 初始化文件描述符表
 */
int vfs_fdtable_init(vfs_fdtable_t *table)
{
    if (!table)
    {
        return -EINVAL;
    }

    memset(table->fds, 0, sizeof(table->fds));
    mutex_init(&table->lock);

    return 0;
}

/**
 * @brief 销毁文件描述符表，关闭所有打开的文件
 */
void vfs_fdtable_destroy(vfs_fdtable_t *table)
{
    if (!table)
    {
        return;
    }

    for (int i = 0; i < VFS_FD_MAX; i++)
    {
        if (table->fds[i])
        {
            vfs_file_t *file = table->fds[i];
            table->fds[i] = NULL;

            /* 调用文件系统的 close */
            if (file->node && file->node->ops && file->node->ops->close)
            {
                file->node->ops->close(file->node->fs_priv, file);
            }

            /* 回退 fd 表引用（对称 vfs_fd_alloc_inner 中的 ref_counter_inc） */
            ref_counter_dec(&file->ref);

            /* 释放节点引用（对称 vfs_open 中的 vfs_node_ref_inc） */
            if (file->node)
            {
                vfs_node_ref_dec(file->node);
            }

            /* 释放文件对象（对称 vfs_open_internal 中的 kmem_alloc） */
            kmem_free(file);
        }
    }
}

/**
 * @brief 在指定任务的文件描述符表中分配一个 fd（内部实现）
 */
static int vfs_fd_alloc_inner(task_t *tk, vfs_file_t *file)
{
    vfs_fdtable_t *table;

    if (!tk || !file)
    {
        return -EINVAL;
    }

    table = &tk->fdtable;

    mutex_lock(&table->lock);
    for (int i = 0; i < VFS_FD_MAX; i++)
    {
        if (!table->fds[i])
        {
            table->fds[i] = file;
            ref_counter_inc(&file->ref);
            mutex_unlock(&table->lock);
            return i;
        }
    }
    mutex_unlock(&table->lock);

    return -EMFILE;
}

/**
 * @brief 为当前任务分配一个文件描述符
 *
 * @param file 文件对象
 * @return int >=0 文件描述符，负值为错误码
 */
int vfs_fd_alloc(vfs_file_t *file)
{
    thread_t *th;

    if (!file)
    {
        return -EINVAL;
    }

    th = thread_get_current();
    if (!th || !th->tk)
    {
        return -EINVAL;
    }

    return vfs_fd_alloc_inner(th->tk, file);
}

/**
 * @brief 为指定任务分配一个文件描述符（用于在创建用户任务时预打开 stdin/stdout/stderr）
 *
 * @param tk   目标任务
 * @param file 文件对象
 * @return int >=0 文件描述符，负值为错误码
 */
int vfs_fd_alloc_in_task(struct task *tk, vfs_file_t *file)
{
    return vfs_fd_alloc_inner((task_t *)tk, file);
}

/**
 * @brief 在指定任务的文件描述符表中释放 fd（内部实现）
 */
static void vfs_fd_free_inner(task_t *tk, int fd)
{
    vfs_fdtable_t *table;
    vfs_file_t *file;

    if (!tk || fd < 0 || fd >= VFS_FD_MAX)
    {
        return;
    }

    table = &tk->fdtable;

    mutex_lock(&table->lock);
    file = table->fds[fd];
    if (file)
    {
        table->fds[fd] = NULL;
        ref_counter_dec(&file->ref);
    }
    mutex_unlock(&table->lock);
}

/**
 * @brief 释放当前任务的文件描述符
 *
 * @param fd 文件描述符
 */
void vfs_fd_free(int fd)
{
    thread_t *th;

    if (fd < 0 || fd >= VFS_FD_MAX)
    {
        return;
    }

    th = thread_get_current();
    if (!th || !th->tk)
    {
        return;
    }

    vfs_fd_free_inner(th->tk, fd);
}

/**
 * @brief 释放指定任务的文件描述符（用于任务清理等跨 task 场景）
 *
 * @param tk 目标任务
 * @param fd 文件描述符
 */
void vfs_fd_free_in_task(struct task *tk, int fd)
{
    vfs_fd_free_inner((task_t *)tk, fd);
}

/**
 * @brief 从指定任务获取文件对象（内部实现）
 */
static vfs_file_t *vfs_fd_get_inner(task_t *tk, int fd)
{
    vfs_fdtable_t *table;
    vfs_file_t *file;

    if (!tk || fd < 0 || fd >= VFS_FD_MAX)
    {
        return NULL;
    }

    table = &tk->fdtable;

    /* 持锁读取，避免与 vfs_fd_alloc 的 data race */
    mutex_lock(&table->lock);
    file = table->fds[fd];
    mutex_unlock(&table->lock);

    return file;
}

/**
 * @brief 从当前任务获取文件对象
 *
 * @param fd 文件描述符
 * @return vfs_file_t* 文件对象，失败返回 NULL
 */
vfs_file_t *vfs_fd_get(int fd)
{
    thread_t *th;
    task_t *tk;

    if (fd < 0 || fd >= VFS_FD_MAX)
    {
        return NULL;
    }

    th = thread_get_current();
    if (!th || !th->tk)
    {
        return NULL;
    }

    tk = th->tk;
    return vfs_fd_get_inner(tk, fd);
}

/**
 * @brief 从指定任务获取文件对象（用于跨 task 场景）
 *
 * @param tk 目标任务
 * @param fd 文件描述符
 * @return vfs_file_t* 文件对象，失败返回 NULL
 */
vfs_file_t *vfs_fd_get_in_task(struct task *tk, int fd)
{
    return vfs_fd_get_inner((task_t *)tk, fd);
}

#endif /* CONFIG_VFS */
