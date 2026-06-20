
#include <thread.h>
#include <slist.h>
#include <kobject.h>
#include <task.h>
#include <string.h>
#include <kmem.h>
#include <util.h>
#include <auto_call.h>
#include <err.h>
#if IS_ENABLED(CONFIG_VFS)
#include <vfs.h>
#endif

static pid_m_t pid_manager;

void pid_m_init(pid_m_t *pid_m)
{
    memset(pid_m, 0, sizeof(pid_m_t));
    mutex_init(&pid_m->lock);
}

static void pid_manager_init(void)
{
    pid_m_init(&pid_manager);
}
INIT_KOBJ(pid_manager_init);
pid_t pid_m_alloc_unlock(pid_m_t *pid_m, task_t *tk)
{
    for (size_t i = 0; i < SYS_PID_MAX; i++)
    {
        if (!MK_GET_BIT(pid_m->bit_map[i / (sizeof(umword_t) * 8)], i % (sizeof(umword_t) * 8)))
        {
            MK_SET_BIT(pid_m->bit_map[i / (sizeof(umword_t) * 8)], i % (sizeof(umword_t) * 8));
            tk->pid = i;
            pid_m->tks[i] = tk;
            return i;
        }
    }
    return -1;
}
pid_t pid_m_alloc(pid_m_t *pid_m, task_t *tk)
{
    pid_t ret;
    mutex_lock(&pid_m->lock);
    ret = pid_m_alloc_unlock(pid_m, tk);
    mutex_unlock(&pid_m->lock);
    return ret;
}
void pid_m_free(pid_m_t *pid_m, pid_t pid)
{
    if (pid < 0 || pid >= SYS_PID_MAX)
    {
        return;
    }
    mutex_lock(&pid_m->lock);
    MK_CLR_BIT(pid_m->bit_map[pid / (sizeof(umword_t) * 8)], pid % (sizeof(umword_t) * 8));
    pid_m->tks[pid] = NULL;
    mutex_unlock(&pid_m->lock);
}

static void task_release(kobject_t *kobj)
{
    task_t *task = container_of(kobj, task_t, kobj);

#if IS_ENABLED(CONFIG_VFS)
    /* 关闭所有打开的文件 */
    vfs_fdtable_destroy(&task->fdtable);
#endif

    /*
     * 释放所有 MPU region slots（含 text 保护和 RAM 保护）。
     * 注意：受保护的 RAM 本身由 thread_release 通过 kmem_free_align 释放。
     */
    task_mem_deinit(&task->mem);

    if (task->pid >= 0)
    {
        pid_m_free(&pid_manager, task->pid);
    }
    kmem_free(task);
}
static void task_init_inner(task_t *task)
{
    kobject_init(&task->kobj, TASK_KOBJ_TYPE);
    slist_init(&task->thread_list);
    task_mem_init(&task->mem);
#if IS_ENABLED(CONFIG_VFS)
    vfs_fdtable_init(&task->fdtable);
#endif
    task->kobj.release = task_release;
    task->pid = -1;
}
void task_attach_thread(task_t *task, thread_t *th)
{
    assert(task);
    assert(th);
    mword_t status;

    status = kobject_lock(&task->kobj);
    kobject_ref_inc(&task->kobj);
    th->tk = task;
    slist_add_append(&task->thread_list, &th->kobj.task_node);
    kobject_unlock(&task->kobj, status);
}
int task_init(task_t *task, int is_lock)
{
    memset(task, 0, sizeof(task_t));
    task_init_inner(task);
    if (is_lock)
    {
        kobject_list_add(&task->kobj);
        task->pid = pid_m_alloc(&pid_manager, task);
    }
    else
    {
        kobject_list_add_unlock(&task->kobj);
        task->pid = pid_m_alloc_unlock(&pid_manager, task);
    }
    if (task->pid < 0)
    {
        return -ENOMEM;
    }
    return 0;
}
task_t *task_create(void)
{
    int ret;

    task_t *task = kmem_alloc(sizeof(task_t));
    if (task)
    {
        int ret;

        ret = task_init(task, TRUE);
        if (ret < 0)
        {
            task_release(&task->kobj);
            return NULL;
        }
    }
    return task;
}
