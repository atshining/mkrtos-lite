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
    spinlock_init(&table->lock);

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
            /* 关闭文件: 调用文件系统的 close */
            vfs_file_t *file = table->fds[i];
            if (file->node && file->node->ops && file->node->ops->close)
            {
                file->node->ops->close(file->node->fs_priv, file);
            }
            table->fds[i] = NULL;
        }
    }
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
    task_t *tk;
    vfs_fdtable_t *table;
    mword_t status;

    if (!file)
    {
        return -EINVAL;
    }

    th = thread_get_current();
    if (!th || !th->tk)
    {
        return -EINVAL;
    }

    tk = th->tk;
    table = &tk->fdtable;

    status = spinlock_lock(&table->lock);
    for (int i = 0; i < VFS_FD_MAX; i++)
    {
        if (!table->fds[i])
        {
            table->fds[i] = file;
            ref_counter_inc(&file->ref);
            spinlock_set(&table->lock, status);
            return i;
        }
    }
    spinlock_set(&table->lock, status);

    return -EMFILE;
}

/**
 * @brief 释放当前任务的文件描述符
 *
 * @param fd 文件描述符
 */
void vfs_fd_free(int fd)
{
    thread_t *th;
    task_t *tk;
    vfs_fdtable_t *table;
    vfs_file_t *file;
    mword_t status;

    if (fd < 0 || fd >= VFS_FD_MAX)
    {
        return;
    }

    th = thread_get_current();
    if (!th || !th->tk)
    {
        return;
    }

    tk = th->tk;
    table = &tk->fdtable;

    status = spinlock_lock(&table->lock);
    file = table->fds[fd];
    if (file)
    {
        table->fds[fd] = NULL;
        ref_counter_dec(&file->ref);
    }
    spinlock_set(&table->lock, status);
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
    vfs_fdtable_t *table;
    vfs_file_t *file;
    mword_t status;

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
    table = &tk->fdtable;

    /* 持锁读取，避免与 vfs_fd_alloc 的 data race */
    status = spinlock_lock(&table->lock);
    file = table->fds[fd];
    spinlock_set(&table->lock, status);

    return file;
}

#endif /* CONFIG_VFS */
