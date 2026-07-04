
#include <thread.h>
#include <slist.h>
#include <kobject.h>
#include <task.h>
#include <string.h>
#include <kmem.h>
#include <util.h>
#include <auto_call.h>
#include <err.h>
#include <cpulock.h>
#if IS_ENABLED(CONFIG_VFS)
#include <vfs.h>
#endif
#include <mutex.h>
#include <semaphore.h>
#include <message_queue.h>
#if IS_ENABLED(CONFIG_CONDVAR)
#include <condvar.h>
#endif
#if IS_ENABLED(CONFIG_RWLOCK)
#include <rwlock.h>
#endif
#include <posix_timer.h>
#include <sync_name.h>
#include <mpu_mem.h>

static mk_pid_m_t pid_manager;
static bool_t pid_manager_inited = FALSE;

static void pid_m_init(mk_pid_m_t *pid_m);

/**
 * @brief PID 管理器早期初始化（幂等）
 *
 * 必须在 mk_knl_task_init() 使用 pid_m_alloc_unlock 之前调用。
 * 通过 mk_sys_auto_call_init() 的二次调用由 pid_manager_inited 守卫保护，
 * 避免 memset 清除已分配给 knl_task 的 bit[0]。
 */
void mk_pid_manager_init(void)
{
    if (pid_manager_inited)
        return;
    pid_m_init(&pid_manager);
    pid_manager_inited = TRUE;
}

static void pid_manager_auto_init(void)
{
    mk_pid_manager_init();
}
MK_INIT_KOBJ(pid_manager_auto_init);

/* ================================================================
 * 已死亡 task 列表 — 由 idle 线程统一回收
 *
 * 当 task 的最后一个线程退出时，task 被加入此列表。
 * idle 线程在安全上下文中调用 mk_kobject_list_remove 触发
 * task_release，避免在 thread_release 中直接销毁 task
 * 导致的调度器状态问题。
 * ================================================================ */

static mk_slist_head_t dead_task_list = SLIST_HEAD_INIT(dead_task_list);

/**
 * @brief 标记 task 为已死亡，加入待回收列表
 *
 * 由 thread_release 在 task 的最后一个线程退出时调用。
 * 仅将 task 加入列表，实际销毁由 idle 线程完成。
 */
void mk_task_mark_dead(mk_task_t *task)
{
    mword_t status = mk_cpulock_lock();
    mk_slist_add_append(&dead_task_list, &task->dead_node);
    mk_cpulock_set(status);
}

/**
 * @brief 回收所有已死亡 task（由 idle 线程调用）
 *
 * 对 dead_task_list 中的每个 task 调用 mk_kobject_list_remove，
 * 触发 task_release → 释放 sync objects / fdtable / MPU / pid / mk_task_t。
 */
void mk_task_reap_dead(void)
{
    mk_slist_head_t *pos;

    for (;;)
    {
        mword_t s = mk_cpulock_lock();
        if (mk_slist_is_empty(&dead_task_list))
        {
            mk_cpulock_set(s);
            break;
        }
        pos = mk_slist_first(&dead_task_list);
        mk_slist_del(pos);
        mk_cpulock_set(s);

        mk_task_t *task = container_of(pos, mk_task_t, dead_node);
        mk_kobject_list_remove(&task->kobj);
    }
}

void pid_m_init(mk_pid_m_t *pid_m)
{
    memset(pid_m, 0, sizeof(mk_pid_m_t));
    mk_mutex_init(&pid_m->lock);
}

pid_t pid_m_alloc_unlock(mk_pid_m_t *pid_m, mk_task_t *tk)
{
    for (size_t i = 0; i < MK_SYS_PID_MAX; i++)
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
pid_t pid_m_alloc(mk_pid_m_t *pid_m, mk_task_t *tk)
{
    pid_t ret;
    mk_mutex_lock(&pid_m->lock);
    ret = pid_m_alloc_unlock(pid_m, tk);
    mk_mutex_unlock(&pid_m->lock);
    return ret;
}
void pid_m_free(mk_pid_m_t *pid_m, pid_t pid)
{
    if (pid < 0 || pid >= MK_SYS_PID_MAX)
    {
        return;
    }
    mk_mutex_lock(&pid_m->lock);
    MK_CLR_BIT(pid_m->bit_map[pid / (sizeof(umword_t) * 8)], pid % (sizeof(umword_t) * 8));
    pid_m->tks[pid] = NULL;
    mk_mutex_unlock(&pid_m->lock);
}

static bool_t task_release(mk_kobject_t *kobj)
{
    mk_task_t *task = container_of(kobj, mk_task_t, kobj);

    /* 销毁所有残留的同步对象 */
    mk_task_sync_cleanup(task);

#if IS_ENABLED(CONFIG_VFS)
    /* 关闭所有打开的文件 */
    mk_vfs_fdtable_destroy(&task->fdtable);
#endif

    /*
     * 释放用户态 RAM（由 mk_app_lunch 通过 mk_mpu_mem_alloc 分配）。
     * mk_mpu_mem_free 内部同时释放 MPU region slots 和堆内存。
     * 在所有线程退出、task_release 被调用时统一释放。
     */
    if (task->mem.usp_ram)
    {
        mk_mpu_mem_free(task, task->mem.usp_ram,
                     task->mem.usp_ram_regions, task->mem.usp_ram_region_count);
        task->mem.usp_ram = NULL;
        task->mem.usp_ram_size = 0;
        task->mem.usp_ram_region_count = 0;
    }

    /*
     * 释放剩余 MPU region slots（text 保护等，RAM 的已由 mk_mpu_mem_free 释放）。
     */
    mk_task_mem_deinit(&task->mem);

    if (task->pid >= 0)
    {
        pid_m_free(&pid_manager, task->pid);
    }
    mk_kmem_free(task);
    return FALSE;
}
static void task_init_inner(mk_task_t *task)
{
    mk_kobject_init(&task->kobj, MK_TASK_KOBJ_TYPE);
    mk_slist_init(&task->thread_list);
    mk_slist_init(&task->dead_node);
    memset(task->sync_table, 0, sizeof(task->sync_table));
    memset(task->sync_bitmap, 0, sizeof(task->sync_bitmap));
    mk_task_mem_init(&task->mem);
    task->text_addr = CONFIG_SYS_TEXT_ADDR;
    task->text_size = CONFIG_SYS_TEXT_SIZE;
#if IS_ENABLED(CONFIG_VFS)
    vfs_fdtable_init(&task->fdtable);
#endif
#if IS_ENABLED(CONFIG_SIGNAL)
    task->sig_pending = 0;
    memset(task->sig_handlers, 0, sizeof(task->sig_handlers));
    task->sig_restorer = NULL;
#endif
    task->kobj.release = task_release;
    task->pid = -1;
}
void mk_task_attach_thread(mk_task_t *task, mk_thread_t *th)
{
    assert(task);
    assert(th);
    mword_t status;

    status = mk_kobject_lock(&task->kobj);
    mk_kobject_ref_inc(&task->kobj);
    th->tk = task;
    mk_slist_add_append(&task->thread_list, &th->task_node);
    mk_kobject_unlock(&task->kobj, status);
}

/**
 * @brief 将线程从所属 task 的 thread_list 中移除
 *
 * 必须在 cpulock 保护下调用。
 */
void mk_task_detach_thread(mk_task_t *task, mk_thread_t *th)
{
    (void)task;
    mk_slist_del(&th->task_node);
    mk_slist_init(&th->task_node);
}

/**
 * @brief 若 task 中无剩余线程，释放 task 级资源并标记 dead
 *
 * 必须在 mk_task_detach_thread 之后、cpulock 释放前调用。
 */
void mk_task_release_if_last(mk_task_t *task)
{
    if (!mk_slist_is_empty(&task->thread_list))
        return;

    if (task->mem.usp_ram)
    {
        mk_mpu_mem_free(task, task->mem.usp_ram,
                     task->mem.usp_ram_regions, task->mem.usp_ram_region_count);
        task->mem.usp_ram = NULL;
        task->mem.usp_ram_size = 0;
        task->mem.usp_ram_region_count = 0;
    }
    mk_task_mark_dead(task);
}

int mk_task_init(mk_task_t *task, int is_lock)
{
    memset(task, 0, sizeof(mk_task_t));
    task_init_inner(task);
    if (is_lock)
    {
        mk_kobject_list_add(&task->kobj);
        task->pid = pid_m_alloc(&pid_manager, task);
    }
    else
    {
        mk_kobject_list_add_unlock(&task->kobj);
        task->pid = pid_m_alloc_unlock(&pid_manager, task);
    }
    if (task->pid < 0)
    {
        return -ENOMEM;
    }
    return 0;
}
mk_task_t *mk_task_create(void)
{
    int ret;

    mk_task_t *task = mk_kmem_alloc_named(sizeof(mk_task_t), "tsk");
    if (task)
    {
        int ret;

        ret = mk_task_init(task, TRUE);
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
int mk_task_sync_alloc(mk_task_t *task, mk_kobject_t *kobj)
{
    mword_t status;
    int i;

    if (!task || !kobj)
        return -EINVAL;

    status = mk_kobject_lock(&task->kobj);

    for (i = 0; i < MK_TASK_SYNC_MAX; i++)
    {
        if (!MK_GET_BIT(task->sync_bitmap[i / (sizeof(umword_t) * 8)],
                        i % (sizeof(umword_t) * 8)))
        {
            MK_SET_BIT(task->sync_bitmap[i / (sizeof(umword_t) * 8)],
                       i % (sizeof(umword_t) * 8));
            task->sync_table[i] = kobj;
            mk_kobject_ref_inc(kobj);
            mk_kobject_handle_ref_inc(kobj);
            mk_kobject_unlock(&task->kobj, status);
            return i;
        }
    }

    mk_kobject_unlock(&task->kobj, status);
    return -ENOMEM;
}

/**
 * @brief 释放同步对象 handle
 */
void mk_task_sync_free(mk_task_t *task, int handle)
{
    mword_t status;
    mk_kobject_t *kobj;

    if (!task || handle < 0 || handle >= MK_TASK_SYNC_MAX)
        return;

    status = mk_kobject_lock(&task->kobj);

    if (!MK_GET_BIT(task->sync_bitmap[handle / (sizeof(umword_t) * 8)],
                    handle % (sizeof(umword_t) * 8)))
    {
        mk_kobject_unlock(&task->kobj, status);
        return;
    }

    kobj = task->sync_table[handle];
    MK_CLR_BIT(task->sync_bitmap[handle / (sizeof(umword_t) * 8)],
               handle % (sizeof(umword_t) * 8));
    task->sync_table[handle] = NULL;

    mk_kobject_unlock(&task->kobj, status);

    /* 释放 mk_task_sync_alloc 时增加的引用计数 */
    mk_kobject_handle_ref_dec(kobj);
    mk_kobject_release_dec_and_check(kobj);
}

/**
 * @brief 通过 handle 查找同步对象
 *
 * @return kobject 指针，失败返回 NULL
 */
mk_kobject_t *mk_task_sync_get(mk_task_t *task, int handle)
{
    mword_t status;
    mk_kobject_t *kobj;

    if (!task || handle < 0 || handle >= MK_TASK_SYNC_MAX)
        return NULL;

    status = mk_kobject_lock(&task->kobj);

    if (!MK_GET_BIT(task->sync_bitmap[handle / (sizeof(umword_t) * 8)],
                    handle % (sizeof(umword_t) * 8)))
    {
        mk_kobject_unlock(&task->kobj, status);
        return NULL;
    }

    kobj = task->sync_table[handle];
    mk_kobject_unlock(&task->kobj, status);
    return kobj;
}

/**
 * @brief 释放同步对象 handle（仅释放本进程引用，不销毁对象）
 *
 * 与 mk_mutex_destroy/mk_sem_destroy 的区别：
 * - mk_sync_close 仅调用 mk_task_sync_free，释放本进程对 kobject 的引用。
 * - 对象在所有引用者释放后才由 release 回调自动销毁。
 * - 适用于命名对象的优雅释放。
 *
 * @param task   当前 task
 * @param handle 同步对象 handle
 * @return 0 成功，-EINVAL handle 无效
 */
int mk_sync_close(mk_task_t *task, int handle)
{
    mk_kobject_t *kobj;
    mword_t status;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj)
        return -EINVAL;

    /* 清除 handle slot */
    status = mk_kobject_lock(&task->kobj);
    if (!MK_GET_BIT(task->sync_bitmap[handle / (sizeof(umword_t) * 8)],
                    handle % (sizeof(umword_t) * 8)))
    {
        mk_kobject_unlock(&task->kobj, status);
        return -EINVAL;
    }
    MK_CLR_BIT(task->sync_bitmap[handle / (sizeof(umword_t) * 8)],
               handle % (sizeof(umword_t) * 8));
    task->sync_table[handle] = NULL;
    mk_kobject_unlock(&task->kobj, status);

    /*
     * 级联释放：handle_ref_dec + release_dec_and_check，
     * handle_refs 归零时自动 unregister 名称 + 销毁对象。
     */
    mk_kobject_handle_release(kobj);
    return 0;
}

/**
 * @brief 按类型销毁内核对象（公共分发器）
 */
static void _sync_destroy_by_type(mk_kobject_t *kobj)
{
    switch (kobj->kobj_type) {
    case MK_MUTEX_KOBJ_TYPE:
        mk_mutex_destroy((mk_mutex_t *)kobj);
        break;
    case MK_SEMAPHORE_KOBJ_TYPE:
        mk_sem_destroy((mk_semaphore_t *)kobj);
        break;
    case MK_MESSAGE_QUEUE_KOBJ_TYPE:
        mk_mq_destroy((mk_message_queue_t *)kobj);
        break;
#if IS_ENABLED(CONFIG_CONDVAR)
    case MK_CONDVAR_KOBJ_TYPE:
        mk_condvar_destroy((mk_condvar_t *)kobj);
        break;
#endif
#if IS_ENABLED(CONFIG_RWLOCK)
    case MK_RWLOCK_KOBJ_TYPE:
        mk_rwlock_destroy((mk_rwlock_t *)kobj);
        break;
#endif
    case MK_POSIX_TIMER_KOBJ_TYPE:
        mk_posix_timer_delete((mk_posix_timer_t *)kobj);
        break;
    default:
        break;
    }
}

/**
 * @brief 释放 handle 引用并级联清理
 *
 * handle_ref_dec + release_dec_and_check，若 handle_refs 归零
 * 则自动解除名称绑定 + 销毁对象。调用后无需手动调 destroy。
 */
void mk_kobject_handle_release(mk_kobject_t *kobj)
{
    mk_kobject_handle_ref_dec(kobj);
    mk_kobject_release_dec_and_check(kobj);

    if (mk_kobject_handle_ref_val(kobj) == 0)
    {
        mk_sync_name_unregister_for_kobj(kobj);
        _sync_destroy_by_type(kobj);
    }
}

/**
 * @brief 清理 task 的所有残留同步对象（task 销毁时调用）
 *
 * 直接扫描 sync_table，无需额外的链表结构。
 * 注意：task 即将销毁，无需持有锁。
 */

void mk_task_sync_cleanup(mk_task_t *task)
{
    if (!task)
        return;

    for (int i = 0; i < MK_TASK_SYNC_MAX; i++)
    {
        if (MK_GET_BIT(task->sync_bitmap[i / (sizeof(umword_t) * 8)],
                       i % (sizeof(umword_t) * 8)))
        {
            mk_kobject_t *kobj = task->sync_table[i];
            int type = kobj->kobj_type;

            /* 清除 handle slot */
            MK_CLR_BIT(task->sync_bitmap[i / (sizeof(umword_t) * 8)],
                       i % (sizeof(umword_t) * 8));
            task->sync_table[i] = NULL;

            /*
             * ★ 先解除命名绑定（若有），防止悬空命名。
             */
            mk_sync_name_unregister_for_kobj(kobj);

            /*
             * 级联释放：handle_ref_dec + release_dec_and_check，
             * handle_refs==0 时自动销毁对象（_sync_destroy_by_type）。
             */
            mk_kobject_handle_release(kobj);
        }
    }
}

/* ================================================================
 * Task 查找与终止
 * ================================================================ */

struct find_task_by_pid_ctx {
    pid_t pid;
    mk_task_t *result;
};

static bool_t task_find_by_pid_cb(mk_kobject_t *kobj, void *arg)
{
    struct find_task_by_pid_ctx *ctx = (struct find_task_by_pid_ctx *)arg;
    mk_task_t *task = container_of(kobj, mk_task_t, kobj);

    if (task->pid == ctx->pid)
    {
        /* kobject_foreach 锁保护下递增引用，无竞争窗口 */
        mk_kobject_ref_inc(&task->kobj);
        ctx->result = task;
        return FALSE;
    }
    return TRUE;
}

/**
 * @brief 按 PID 查找 task（返回已持有引用的指针）
 *
 * @param pid 进程 ID
 * @return task 指针（已引用），或 NULL 未找到
 * @note 调用者使用完毕后必须 mk_kobject_release_dec_and_check(&task->kobj)
 */
mk_task_t *mk_task_find_by_pid(pid_t pid)
{
    struct find_task_by_pid_ctx ctx = { .pid = pid, .result = NULL };
    mk_kobject_foreach(MK_TASK_KOBJ_TYPE, task_find_by_pid_cb, &ctx);
    return ctx.result;
}

/**
 * @brief 杀死指定 task 中的所有线程
 *
 * 遍历 task->thread_list，对每个非当前、非 IDLE 的线程调用
 * mk_thread_delete（设置 deferred_cb + 必要时 force_wakeup）。
 *
 * 若当前线程属于此 task，最后调用 mk_thread_delete(self)
 * 触发 thread_exit_arch，永不返回。
 *
 * 若 task 没有任何可 kill 的线程（空 task 或所有线程均为 IDLE），
 * 则直接调用 mk_task_mark_dead 将 task 加入 dead_task_list，
 * 由 idle 线程统一回收。否则 task 将永远泄漏 — 因为没有任何
 * 线程会触发 deferred cleanup 链。
 *
 * cpulock 保护遍历期间 thread_list 不被并发修改。
 *
 * @param task 目标 task
 */
void mk_task_kill(mk_task_t *task)
{
    if (!task)
        return;

    mk_thread_t *th;
    mk_thread_t *self = mk_thread_get_current();
    bool_t killed_any = FALSE;

    mword_t s = mk_cpulock_lock();

    mk_slist_foreach(th, &task->thread_list, task_node)
    {
        if (th == self)
            continue;

        if (mk_thread_get_status(th) & MK_THREAD_IDLE)
            continue;

        mk_thread_delete(th);
        killed_any = TRUE;
    }

    mk_cpulock_set(s);

    /* 若当前线程属于此 task，最后自杀 → 永不返回 */
    if (self->tk == task)
    {
        mk_thread_delete(self);
        __builtin_unreachable();
    }

    /*
     * 当前线程不属于目标 task：
     *
     * - 若无线程可杀（空 task 或全 IDLE）：直接 mark_dead
     * - 若杀死了线程：deferred_cb 已置位，线程将在后续调度点
     *   执行 thread_exit_arch → thread_release → 最后一个线程触发
     *   mk_task_release_if_last → mk_task_mark_dead
     */
    if (!killed_any)
        mk_task_mark_dead(task);
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_task_create);
MK_EXPORT_SYMBOL(mk_task_init);
MK_EXPORT_SYMBOL(mk_task_find_by_pid);
