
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
#include <mutex.h>
#include <semaphore.h>
#include <message_queue.h>
#include <sync_name.h>
#include <mpu_mem.h>

static pid_m_t pid_manager;

/* ================================================================
 * 已死亡 task 列表 — 由 idle 线程统一回收
 *
 * 当 task 的最后一个线程退出时，task 被加入此列表。
 * idle 线程在安全上下文中调用 kobject_list_remove 触发
 * task_release，避免在 thread_release 中直接销毁 task
 * 导致的调度器状态问题。
 * ================================================================ */

static slist_head_t dead_task_list = SLIST_HEAD_INIT(dead_task_list);

/**
 * @brief 标记 task 为已死亡，加入待回收列表
 *
 * 由 thread_release 在 task 的最后一个线程退出时调用。
 * 仅将 task 加入列表，实际销毁由 idle 线程完成。
 */
void task_mark_dead(task_t *task)
{
    mword_t status = cpulock_lock();
    slist_add_append(&dead_task_list, &task->dead_node);
    cpulock_set(status);
}

/**
 * @brief 回收所有已死亡 task（由 idle 线程调用）
 *
 * 对 dead_task_list 中的每个 task 调用 kobject_list_remove，
 * 触发 task_release → 释放 sync objects / fdtable / MPU / pid / task_t。
 */
void task_reap_dead(void)
{
    slist_head_t *pos;

    for (;;)
    {
        mword_t s = cpulock_lock();
        if (slist_is_empty(&dead_task_list))
        {
            cpulock_set(s);
            break;
        }
        pos = slist_first(&dead_task_list);
        slist_del(pos);
        cpulock_set(s);

        task_t *task = container_of(pos, task_t, dead_node);
        kobject_list_remove(&task->kobj);
    }
}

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

static bool_t task_release(kobject_t *kobj)
{
    task_t *task = container_of(kobj, task_t, kobj);

    /* 销毁所有残留的同步对象 */
    task_sync_cleanup(task);

#if IS_ENABLED(CONFIG_VFS)
    /* 关闭所有打开的文件 */
    vfs_fdtable_destroy(&task->fdtable);
#endif

    /*
     * 释放用户态 RAM（由 app_lunch 通过 mpu_mem_alloc 分配）。
     * mpu_mem_free 内部同时释放 MPU region slots 和堆内存。
     * 在所有线程退出、task_release 被调用时统一释放。
     */
    if (task->mem.usp_ram)
    {
        mpu_mem_free(task, task->mem.usp_ram,
                     task->mem.usp_ram_regions, task->mem.usp_ram_region_count);
        task->mem.usp_ram = NULL;
        task->mem.usp_ram_size = 0;
        task->mem.usp_ram_region_count = 0;
    }

    /*
     * 释放剩余 MPU region slots（text 保护等，RAM 的已由 mpu_mem_free 释放）。
     */
    task_mem_deinit(&task->mem);

    if (task->pid >= 0)
    {
        pid_m_free(&pid_manager, task->pid);
    }
    kmem_free(task);
    return FALSE;
}
static void task_init_inner(task_t *task)
{
    kobject_init(&task->kobj, TASK_KOBJ_TYPE);
    slist_init(&task->thread_list);
    slist_init(&task->dead_node);
    memset(task->sync_table, 0, sizeof(task->sync_table));
    memset(task->sync_bitmap, 0, sizeof(task->sync_bitmap));
    task_mem_init(&task->mem);
    task->text_addr = CONFIG_SYS_TEXT_ADDR;
    task->text_size = CONFIG_SYS_TEXT_SIZE;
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

/**
 * @brief 将线程从所属 task 的 thread_list 中移除
 *
 * 必须在 cpulock 保护下调用。
 */
void task_detach_thread(task_t *task, thread_t *th)
{
    (void)task;
    slist_del(&th->kobj.task_node);
    slist_init(&th->kobj.task_node);
}

/**
 * @brief 若 task 中无剩余线程，释放 task 级资源并标记 dead
 *
 * 必须在 task_detach_thread 之后、cpulock 释放前调用。
 */
void task_release_if_last(task_t *task)
{
    if (!slist_is_empty(&task->thread_list))
        return;

    if (task->mem.usp_ram)
    {
        mpu_mem_free(task, task->mem.usp_ram,
                     task->mem.usp_ram_regions, task->mem.usp_ram_region_count);
        task->mem.usp_ram = NULL;
        task->mem.usp_ram_size = 0;
        task->mem.usp_ram_region_count = 0;
    }
    task_mark_dead(task);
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

/* ================================================================
 * Per-task 同步对象管理
 * ================================================================ */

/**
 * @brief 为同步对象分配 handle
 *
 * @param task 当前 task
 * @param kobj 同步对象的 kobject 指针
 * @return >=0 handle，-ENOMEM 表满
 */
int task_sync_alloc(task_t *task, kobject_t *kobj)
{
    mword_t status;
    int i;

    if (!task || !kobj)
        return -EINVAL;

    status = kobject_lock(&task->kobj);

    for (i = 0; i < TASK_SYNC_MAX; i++)
    {
        if (!MK_GET_BIT(task->sync_bitmap[i / (sizeof(umword_t) * 8)],
                        i % (sizeof(umword_t) * 8)))
        {
            MK_SET_BIT(task->sync_bitmap[i / (sizeof(umword_t) * 8)],
                       i % (sizeof(umword_t) * 8));
            task->sync_table[i] = kobj;
            kobject_ref_inc(kobj);
            kobject_unlock(&task->kobj, status);
            return i;
        }
    }

    kobject_unlock(&task->kobj, status);
    return -ENOMEM;
}

/**
 * @brief 释放同步对象 handle
 */
void task_sync_free(task_t *task, int handle)
{
    mword_t status;
    kobject_t *kobj;

    if (!task || handle < 0 || handle >= TASK_SYNC_MAX)
        return;

    status = kobject_lock(&task->kobj);

    if (!MK_GET_BIT(task->sync_bitmap[handle / (sizeof(umword_t) * 8)],
                    handle % (sizeof(umword_t) * 8)))
    {
        kobject_unlock(&task->kobj, status);
        return;
    }

    kobj = task->sync_table[handle];
    MK_CLR_BIT(task->sync_bitmap[handle / (sizeof(umword_t) * 8)],
               handle % (sizeof(umword_t) * 8));
    task->sync_table[handle] = NULL;

    kobject_unlock(&task->kobj, status);

    /* 释放 task_sync_alloc 时加的引用计数 */
    kobject_release_dec_and_check(kobj);
}

/**
 * @brief 通过 handle 查找同步对象
 *
 * @return kobject 指针，失败返回 NULL
 */
kobject_t *task_sync_get(task_t *task, int handle)
{
    mword_t status;
    kobject_t *kobj;

    if (!task || handle < 0 || handle >= TASK_SYNC_MAX)
        return NULL;

    status = kobject_lock(&task->kobj);

    if (!MK_GET_BIT(task->sync_bitmap[handle / (sizeof(umword_t) * 8)],
                    handle % (sizeof(umword_t) * 8)))
    {
        kobject_unlock(&task->kobj, status);
        return NULL;
    }

    kobj = task->sync_table[handle];
    kobject_unlock(&task->kobj, status);
    return kobj;
}

/**
 * @brief 释放同步对象 handle（仅释放本进程引用，不销毁对象）
 *
 * 与 mutex_destroy/sem_destroy 的区别：
 * - sync_close 仅调用 task_sync_free，释放本进程对 kobject 的引用。
 * - 对象在所有引用者释放后才由 release 回调自动销毁。
 * - 适用于命名对象的优雅释放。
 *
 * @param task   当前 task
 * @param handle 同步对象 handle
 * @return 0 成功，-EINVAL handle 无效
 */
int sync_close(task_t *task, int handle)
{
    kobject_t *kobj;

    kobj = task_sync_get(task, handle);
    if (!kobj)
        return -EINVAL;

    task_sync_free(task, handle);
    return 0;
}

/**
 * @brief 清理 task 的所有残留同步对象（task 销毁时调用）
 *
 * 直接扫描 sync_table，无需额外的链表结构。
 * 注意：task 即将销毁，无需持有锁。
 */
void task_sync_cleanup(task_t *task)
{
    if (!task)
        return;

    for (int i = 0; i < TASK_SYNC_MAX; i++)
    {
        if (MK_GET_BIT(task->sync_bitmap[i / (sizeof(umword_t) * 8)],
                       i % (sizeof(umword_t) * 8)))
        {
            kobject_t *kobj = task->sync_table[i];
            int type = kobj->kobj_type;

            /* 清除 handle slot */
            MK_CLR_BIT(task->sync_bitmap[i / (sizeof(umword_t) * 8)],
                       i % (sizeof(umword_t) * 8));
            task->sync_table[i] = NULL;

            /*
             * ★ 先解除命名绑定（若有），防止悬空命名。
             * 未命名对象无条目，此调用为空操作。
             */
            sync_name_unregister_for_kobj(kobj);

            /*
             * 销毁内核对象（唤醒等待者 + kobject_list_remove 减引用）
             * 再减一次对应 task_sync_alloc 中的 kobject_ref_inc
             */
            if (type == MUTEX_KOBJ_TYPE)
                mutex_destroy((mutex_t *)kobj);
            else if (type == SEMAPHORE_KOBJ_TYPE)
                sem_destroy((semaphore_t *)kobj);
            else if (type == MESSAGE_QUEUE_KOBJ_TYPE)
                mq_destroy((message_queue_t *)kobj);

            kobject_release_dec_and_check(kobj);
        }
    }
}
