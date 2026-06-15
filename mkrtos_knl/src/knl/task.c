
#include <thread.h>
#include <slist.h>
#include <kobject.h>
#include <task.h>
#include <string.h>
#include <kmem.h>
#include <util.h>
#if IS_ENABLED(CONFIG_VFS)
#include <vfs.h>
#endif

static pid_m_t pid_manager;

void pid_m_init(pid_m_t *pid_m)
{
    memset(pid_m, 0, sizeof(pid_m_t));
    spinlock_init(&pid_m->lock);
}
pid_t pid_m_alloc(pid_m_t *pid_m, task_t *tk)
{
    mword_t status;
    status = spinlock_lock(&pid_m->lock);
    for (size_t i = 0; i < SYS_PID_MAX; i++)
    {
        if (!MK_GET_BIT(pid_m->bit_map[i / (sizeof(umword_t) * 8)], i % (sizeof(umword_t) * 8)))
        {
            MK_SET_BIT(pid_m->bit_map[i / (sizeof(umword_t) * 8)], i % (sizeof(umword_t) * 8));
            tk->pid = i;
            pid_m->tks[i] = tk;
            spinlock_set(&pid_m->lock, status);
            return i;
        }
    }
    spinlock_set(&pid_m->lock, status);
    return -1;
}
void pid_m_free(pid_m_t *pid_m, pid_t pid)
{
    mword_t status;
    if (pid < 0 || pid >= SYS_PID_MAX)
    {
        return;
    }
    status = spinlock_lock(&pid_m->lock);
    MK_CLR_BIT(pid_m->bit_map[pid / (sizeof(umword_t) * 8)], pid % (sizeof(umword_t) * 8));
    pid_m->tks[pid] = NULL;
    spinlock_set(&pid_m->lock, status);
}

static void task_release(kobject_t *kobj)
{
    task_t *task = container_of(kobj, task_t, kobj);

#if IS_ENABLED(CONFIG_VFS)
    /* 关闭所有打开的文件 */
    vfs_fdtable_destroy(&task->fdtable);
#endif

    if (task->pid >= 0)
    {
        pid_m_free(&pid_manager, task->pid);
    }
    kmem_free(task);
}
static void task_init(task_t *task)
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

task_t *task_create(void)
{
    task_t *task = kmem_alloc(sizeof(task_t));
    if (task)
    {
        memset(task, 0, sizeof(task_t));
        task_init(task);
        kobject_list_add(&task->kobj);
        task->pid = pid_m_alloc(&pid_manager, task);
        if (task->pid < 0)
        {
            task_release(&task->kobj);
            return NULL;
        }
    }
    return task;
}
