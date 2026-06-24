
#include <asm/thread_arch.h>
#include <err.h>
#include <util.h>
#include <sys/syscall_nr.h>
#if IS_ENABLED(CONFIG_VFS)
#include <vfs.h>
#include <poll.h>
#endif
#include <mutex.h>
#include <semaphore.h>
#include <message_queue.h>
#include <sync_name.h>
#include <ref.h>
#include <task.h>
#include <thread.h>
#include <wait.h>
#include <cpulock.h>
#include <time.h>

typedef long (syscall_t)(entry_frame_t *entry);

/* 从 entry_frame 提取 syscall 参数 */
#define SYSCALL_ARG0(entry) ((entry)->ef_hard.rg0[0])
#define SYSCALL_ARG1(entry) ((entry)->ef_hard.rg0[1])
#define SYSCALL_ARG2(entry) ((entry)->ef_hard.rg0[2])
#define SYSCALL_ARG3(entry) ((entry)->ef_hard.rg0[3])

/* ================================================================
 * 文件操作系统调用实现 (需要 CONFIG_VFS)
 * ================================================================ */

#if IS_ENABLED(CONFIG_VFS)
static long sys_open(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    int flags = (int)SYSCALL_ARG1(entry);
    return vfs_open(path, flags);
}

static long sys_close(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    return vfs_close(fd);
}

static long sys_read(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    uint8_t *buf = (uint8_t *)(umword_t)SYSCALL_ARG1(entry);
    size_t len = (size_t)SYSCALL_ARG2(entry);
    return vfs_read(fd, buf, len);
}

static long sys_write(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    const uint8_t *buf = (const uint8_t *)(umword_t)SYSCALL_ARG1(entry);
    size_t len = (size_t)SYSCALL_ARG2(entry);
    return vfs_write(fd, buf, len);
}

static long sys_lseek(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    off_t offset = (off_t)SYSCALL_ARG1(entry);
    int whence = (int)SYSCALL_ARG2(entry);
    return vfs_lseek(fd, offset, whence);
}

static long sys_ioctl(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    int cmd = (int)SYSCALL_ARG1(entry);
    void *arg = (void *)(umword_t)SYSCALL_ARG2(entry);
    return vfs_ioctl(fd, cmd, arg);
}

static long sys_stat(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    struct stat *buf = (struct stat *)(umword_t)SYSCALL_ARG1(entry);
    return vfs_stat(path, buf);
}

static long sys_fstat(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    struct stat *buf = (struct stat *)(umword_t)SYSCALL_ARG1(entry);
    return vfs_fstat(fd, buf);
}

static long sys_lstat(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    struct stat *buf = (struct stat *)(umword_t)SYSCALL_ARG1(entry);
    return vfs_stat(path, buf);
}

static long sys_mkdir(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    return vfs_mkdir(path);
}

static long sys_rmdir(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    return vfs_rmdir(path);
}

static long sys_unlink(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    return vfs_unlink(path);
}

static long sys_rename(entry_frame_t *entry)
{
    const char *oldpath = (const char *)(umword_t)SYSCALL_ARG0(entry);
    const char *newpath = (const char *)(umword_t)SYSCALL_ARG1(entry);
    return vfs_rename(oldpath, newpath);
}

static long sys_poll(entry_frame_t *entry)
{
    struct pollfd *fds = (struct pollfd *)(umword_t)SYSCALL_ARG0(entry);
    nfds_t nfds = (nfds_t)SYSCALL_ARG1(entry);
    int timeout_ms = (int)SYSCALL_ARG2(entry);
    return vfs_poll(fds, nfds, timeout_ms);
}
#else
#define sys_open   NULL
#define sys_close  NULL
#define sys_read   NULL
#define sys_write  NULL
#define sys_lseek  NULL
#define sys_ioctl  NULL
#define sys_stat   NULL
#define sys_fstat  NULL
#define sys_lstat  NULL
#define sys_mkdir  NULL
#define sys_rmdir  NULL
#define sys_unlink NULL
#define sys_rename NULL
#define sys_poll   NULL
#endif /* CONFIG_VFS */


/* ================================================================
 * 同步对象系统调用实现
 *
 * 注意：sys_mutex_lock (21) 和 sys_sem_wait (26) 仍保留在 syscall
 * table 中以保持 ABI 兼容，但用户态已不再调用它们 —— 用户态
 * mutex_lock()/sem_wait() 现在将 ms 转为 ns 后直接调用对应的
 * _ns 变体 (31/32)，消除不必要的 ms→ns→ms→ns 双重转换。
 * ================================================================ */

static long sys_mutex_create(entry_frame_t *entry)
{
    (void)entry;
    task_t *task = task_get_current();
    mutex_t *mutex;
    int handle;

    mutex = mutex_create();
    if (!mutex)
        return -ENOMEM;

    handle = task_sync_alloc(task, &mutex->kobj);
    if (handle < 0)
    {
        /* 仅从全局列表移除即释放内存，无需 mutex_destroy：
         * 对象刚创建，无等待者，无需 wakeup + thread_schedule */
        kobject_list_remove(&mutex->kobj);
        return handle;
    }

    return handle;
}

/**
 * @brief [保留] 毫秒超时互斥锁 — 用户态已不再调用，保留仅用于 ABI 兼容
 *
 * 用户态 mutex_lock() 现在将 ms 转换为 ns 后调用 sys_mutex_lock_ns (31)，
 * 消除了用户态 ms → 内核 ms → 内核 ns 的双重转换。
 */
static long sys_mutex_lock(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    umword_t timeout_ms = SYSCALL_ARG1(entry);
    task_t *task = task_get_current();
    kobject_t *kobj;
    mutex_t *mutex;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MUTEX_KOBJ_TYPE)
        return -EINVAL;

    mutex = container_of(kobj, mutex_t, kobj);

    if (timeout_ms == WAIT_FOREVER)
        return mutex_lock(mutex);
    else
        return mutex_lock_timeout(mutex, timeout_ms);
}

static long sys_mutex_trylock(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    task_t *task = task_get_current();
    kobject_t *kobj;
    mutex_t *mutex;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MUTEX_KOBJ_TYPE)
        return -EINVAL;

    mutex = container_of(kobj, mutex_t, kobj);
    return mutex_trylock(mutex);
}

static long sys_mutex_unlock(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    task_t *task = task_get_current();
    kobject_t *kobj;
    mutex_t *mutex;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MUTEX_KOBJ_TYPE)
        return -EINVAL;

    mutex = container_of(kobj, mutex_t, kobj);
    return mutex_unlock(mutex);
}

static long sys_mutex_destroy(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    task_t *task = task_get_current();
    kobject_t *kobj;
    mutex_t *mutex;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MUTEX_KOBJ_TYPE)
        return -EINVAL;

    mutex = container_of(kobj, mutex_t, kobj);

    /* 先解除名称绑定（若有），防止悬空命名 */
    sync_name_unregister_for_kobj(kobj);

    /* 先从 task 的 handle 表移除（减 task 引用），再销毁内核对象 */
    task_sync_free(task, handle);
    mutex_destroy(mutex);

    return 0;
}

static long sys_sem_create(entry_frame_t *entry)
{
    int initial_count = (int)SYSCALL_ARG0(entry);
    int max_count = (int)SYSCALL_ARG1(entry);
    task_t *task = task_get_current();
    semaphore_t *sem;
    int handle;


    sem = sem_create(initial_count, max_count);
    if (!sem)
        return -ENOMEM;

    handle = task_sync_alloc(task, &sem->kobj);
    if (handle < 0)
    {
        /* 仅从全局列表移除即释放内存，无需 sem_destroy：
         * 对象刚创建，无等待者，无需 wakeup + thread_schedule */
        kobject_list_remove(&sem->kobj);
        return handle;
    }

    return handle;
}

/**
 * @brief [保留] 毫秒超时信号量 — 用户态已不再调用，保留仅用于 ABI 兼容
 *
 * 用户态 sem_wait() 现在将 ms 转换为 ns 后调用 sys_sem_wait_ns (32)，
 * 消除了用户态 ms → 内核 ms → 内核 ns 的双重转换。
 */
static long sys_sem_wait(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    umword_t timeout_ms = SYSCALL_ARG1(entry);
    task_t *task = task_get_current();
    kobject_t *kobj;
    semaphore_t *sem;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, semaphore_t, kobj);

    if (timeout_ms == WAIT_FOREVER)
        return sem_wait(sem);
    else
        return sem_wait_timeout(sem, timeout_ms);
}

static long sys_sem_trywait(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    task_t *task = task_get_current();
    kobject_t *kobj;
    semaphore_t *sem;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, semaphore_t, kobj);
    return sem_trywait(sem);
}

static long sys_sem_post(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    task_t *task = task_get_current();
    kobject_t *kobj;
    semaphore_t *sem;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, semaphore_t, kobj);
    return sem_post(sem);
}

static long sys_sem_destroy(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    task_t *task = task_get_current();
    kobject_t *kobj;
    semaphore_t *sem;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, semaphore_t, kobj);

    /* 先解除名称绑定（若有），防止悬空命名 */
    sync_name_unregister_for_kobj(kobj);

    /* 先从 task 的 handle 表移除，再销毁内核对象 */
    task_sync_free(task, handle);
    sem_destroy(sem);

    return 0;
}

static long sys_sem_get_count(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    task_t *task = task_get_current();
    kobject_t *kobj;
    semaphore_t *sem;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, semaphore_t, kobj);
    return sem_get_count(sem);
}

/* ================================================================
 * 同步对象纳秒级超时系统调用
 *
 * 64 位 timeout_ns 由两个 32 位参数拼接：
 *   timeout_ns = arg1 | (arg2 << 32)
 * ================================================================ */

static long sys_mutex_lock_ns(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG1(entry)
                        | ((uint64_t)SYSCALL_ARG2(entry) << 32);
    task_t *task = task_get_current();
    kobject_t *kobj;
    mutex_t *mutex;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MUTEX_KOBJ_TYPE)
        return -EINVAL;

    mutex = container_of(kobj, mutex_t, kobj);
    return mutex_lock_timeout_ns(mutex, timeout_ns);
}

static long sys_sem_wait_ns(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG1(entry)
                        | ((uint64_t)SYSCALL_ARG2(entry) << 32);
    task_t *task = task_get_current();
    kobject_t *kobj;
    semaphore_t *sem;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, semaphore_t, kobj);
    return sem_wait_timeout_ns(sem, timeout_ns);
}

/* ================================================================
 * 命名同步对象系统调用
 * ================================================================ */

/**
 * @brief 创建命名同步对象
 *
 * @param type  0=mutex, 1=semaphore, 2=message_queue
 * @param name  名称指针（用户态字符串）
 * @param arg1  semaphore: initial_count; mq: max_msgs
 * @param arg2  semaphore: max_count;    mq: msg_size
 * @return >=0 handle，<0 负 errno
 */
static long sys_sync_create_named(entry_frame_t *entry)
{
    int type = (int)SYSCALL_ARG0(entry);
    const char *name = (const char *)(umword_t)SYSCALL_ARG1(entry);
    int arg1 = (int)SYSCALL_ARG2(entry);
    int arg2 = (int)SYSCALL_ARG3(entry);
    task_t *task = task_get_current();
    kobject_t *kobj = NULL;
    bool_t existed = FALSE;
    int handle;

    if (!name)
        return -EINVAL;

    switch (type) {
    case 0: { /* mutex */
        mutex_t *m = mutex_create_named(name, &existed);
        if (!m)
            return -ENOMEM;
        kobj = &m->kobj;
        break;
    }
    case 1: { /* semaphore */
        semaphore_t *s = sem_create_named(name, arg1, arg2, &existed);
        if (!s)
            return -ENOMEM;
        kobj = &s->kobj;
        break;
    }
    case 2: { /* message queue */
        message_queue_t *q = mq_create_named(name, (size_t)arg1,
                                              (size_t)arg2, &existed);
        if (!q)
            return -ENOMEM;
        kobj = &q->kobj;
        break;
    }
    default:
        return -EINVAL;
    }

    handle = task_sync_alloc(task, kobj);
    if (handle < 0)
    {
        /*
         * 清理策略取决于对象来源：
         * - 已存在：仅释放 lookup 时增加的引用
         * - 新创建：移除名称注册 + 全局列表条目
         */
        if (existed)
        {
            kobject_release_dec_and_check(kobj);
        }
        else
        {
            sync_name_unregister_for_kobj(kobj);
            kobject_list_remove(kobj);
        }
        return handle;
    }

    return handle;
}

/**
 * @brief 通过名称打开已有同步对象
 *
 * @param type 0=mutex, 1=semaphore, 2=message_queue
 * @param name 名称指针（用户态字符串）
 * @return >=0 handle，-ENOENT 未找到，-ENOMEM handle 表满
 */
static long sys_sync_open_named(entry_frame_t *entry)
{
    int type = (int)SYSCALL_ARG0(entry);
    const char *name = (const char *)(umword_t)SYSCALL_ARG1(entry);
    task_t *task = task_get_current();
    enum knl_obj_type ktype;
    kobject_t *kobj;
    int handle;

    if (!name)
        return -EINVAL;

    switch (type) {
    case 0: ktype = MUTEX_KOBJ_TYPE;        break;
    case 1: ktype = SEMAPHORE_KOBJ_TYPE;    break;
    case 2: ktype = MESSAGE_QUEUE_KOBJ_TYPE;break;
    default: return -EINVAL;
    }

    kobj = sync_name_lookup(name, ktype);
    if (!kobj)
        return -ENOENT;

    handle = task_sync_alloc(task, kobj);
    if (handle < 0)
    {
        /* 释放 lookup 时获取的引用 */
        kobject_release_dec_and_check(kobj);
        return handle;
    }

    return handle;
}

/**
 * @brief 释放同步对象 handle（优雅释放，不销毁底层对象）
 */
static long sys_sync_close(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    task_t *task = task_get_current();

    return sync_close(task, handle);
}

/**
 * @brief 查询同步对象引用计数
 */
static long sys_sync_get_refcount(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    task_t *task = task_get_current();
    kobject_t *kobj;

    kobj = task_sync_get(task, handle);
    if (!kobj)
        return -EINVAL;

    return (long)ref_counter_val(&kobj->inc);
}

/* ================================================================
 * 消息队列用户态系统调用
 * ================================================================ */

static long sys_mq_send(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    const void *data = (const void *)(umword_t)SYSCALL_ARG1(entry);
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG2(entry)
                        | ((uint64_t)SYSCALL_ARG3(entry) << 32);
    task_t *task = task_get_current();
    kobject_t *kobj;
    message_queue_t *mq;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MESSAGE_QUEUE_KOBJ_TYPE)
        return -EINVAL;

    mq = container_of(kobj, message_queue_t, kobj);
    return mq_send_timeout_ns(mq, data, timeout_ns);
}

static long sys_mq_recv(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    void *buf = (void *)(umword_t)SYSCALL_ARG1(entry);
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG2(entry)
                        | ((uint64_t)SYSCALL_ARG3(entry) << 32);
    task_t *task = task_get_current();
    kobject_t *kobj;
    message_queue_t *mq;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MESSAGE_QUEUE_KOBJ_TYPE)
        return -EINVAL;

    mq = container_of(kobj, message_queue_t, kobj);
    ssize_t ret = mq_recv_timeout_ns(mq, buf, timeout_ns);
    return (long)ret;
}

static long sys_mq_get_count(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    task_t *task = task_get_current();
    kobject_t *kobj;
    message_queue_t *mq;

    kobj = task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MESSAGE_QUEUE_KOBJ_TYPE)
        return -EINVAL;

    mq = container_of(kobj, message_queue_t, kobj);
    return (long)mq_get_count(mq);
}

/* ================================================================
 * 睡眠系统调用
 * ================================================================ */

/**
 * @brief 挂起当前线程指定纳秒数
 *
 * 64 位 timeout_ns 由两个 32 位参数拼接：
 *   timeout_ns = arg0 | (arg1 << 32)
 *
 * 让出 CPU 使 idle 线程有机会回收僵尸资源。
 * 基于高精度 schedule_timeout_ns，精度为纳秒级。
 *
 * @param timeout_ns 挂起纳秒数，0 = 立即返回，WAIT_FOREVER_NS = 永久等待
 * @return >0 被提前唤醒（剩余纳秒），0 超时到期，<0 异常唤醒
 */
static long sys_sleep_ns(entry_frame_t *entry)
{
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG0(entry)
                        | ((uint64_t)SYSCALL_ARG1(entry) << 32);

    return (long)schedule_timeout_ns(timeout_ns);
}

/* ================================================================
 * 线程系统调用实现
 * ================================================================ */

/**
 * @brief 创建用户态线程
 *
 * 在当前 task 中创建一个新线程，共享 task 的用户 RAM。
 * 调用者预分配用户栈，线程入口通过 R0 接收 arg。
 *
 * @return >=0 tid，<0 负 errno
 */
static long sys_thread_create(entry_frame_t *entry)
{
    void *entry_pc = (void *)(umword_t)SYSCALL_ARG0(entry);
    void *stack    = (void *)(umword_t)SYSCALL_ARG1(entry);
    size_t stack_size = (size_t)SYSCALL_ARG2(entry);
    void *arg      = (void *)(umword_t)SYSCALL_ARG3(entry);
    task_t *tk;
    thread_t *cur, *th;
    umword_t ram_base;
    int prio;
    entry_frame_t *ef;

    /* 参数校验 */
    if (!stack || stack_size < 256)
        return -EINVAL;

    tk  = task_get_current();
    cur = thread_get_current();

    ram_base = (umword_t)tk->mem.usp_ram;
    if (!ram_base)
        return -ENOTSUP;

    prio = thread_get_prio(cur);

    /*
     * 用户态线程的内核栈仅用于 syscall/异常处理，2KB 足够。
     * 用户栈（调用者预分配）才是主要执行栈。
     */
    th = thread_create(2048, prio);
    if (!th)
        return -ENOMEM;

    task_attach_thread(tk, th);

    thread_user_ef_set(th, entry_pc, ram_base,
                       (void *)((umword_t)stack + stack_size), 0, NULL);

    /*
     * 覆写 R0 为入口参数。entry_frame_t 由 thread_user_ef_set
     * 构建在用户栈上，存放在 th->sp.user_sp 中。
     */
    ef = th->sp.user_sp;
    ef->ef_hard.rg0[0] = (umword_t)arg;

    /* spawn 线程不拥有用户 RAM（task 级资源） */
    th->usp_bottom = NULL;
    th->usp_size   = 0;

    thread_run(th);

    return (long)th->tid;
}

/**
 * @brief 退出当前线程
 *
 * 若当前线程为主线程（usp_bottom != NULL），通过 thread_delete
 * 删除 task 中所有其他线程，确保 task 关闭时无残留线程。
 * 最后调用 thread_delete(self) 退出自身，永不返回。
 */
static long sys_thread_exit(entry_frame_t *entry)
{
    thread_t *cur = thread_get_current();
    task_t *tk = cur->tk;

    (void)entry;

    /*
     * 主线程退出 → task 关闭：统一通过 thread_delete 删除所有其他线程。
     * cpulock 支持嵌套：外层持锁保护 slist_foreach 迭代安全，
     * thread_delete 内部的 cpulock_lock/set 不影响外层状态。
     */
    if (cur->usp_bottom != NULL && tk)
    {
        thread_t *other;
        mword_t s = cpulock_lock();

        slist_foreach(other, &tk->thread_list, kobj.task_node)
        {
            if (other == cur)
                continue;

            if (thread_get_status(other) & THREAD_IDLE)
                continue;

            thread_delete(other);
        }

        cpulock_set(s);
    }

    /* 统一通过 thread_delete 退出自身 */
    thread_delete(cur);

    /* never reaches here */
    __builtin_unreachable();
}

/* ================================================================
 * 系统调用表
 * ================================================================ */

syscall_t *syscall_table[] = {
    NULL,         // 0  SYSCALL_REBOOT
    sys_open,     // 1  SYSCALL_OPEN
    sys_close,    // 2  SYSCALL_CLOSE
    sys_read,     // 3  SYSCALL_READ
    sys_write,    // 4  SYSCALL_WRITE
    sys_lseek,    // 5  SYSCALL_LSEEK
    sys_ioctl,    // 6  SYSCALL_IOCTL
    sys_stat,     // 7  SYSCALL_STAT
    sys_fstat,    // 8  SYSCALL_FSTAT
    sys_lstat,    // 9  SYSCALL_LSTAT
    sys_mkdir,    // 10 SYSCALL_MKDIR
    sys_rmdir,    // 11 SYSCALL_RMDIR
    sys_unlink,   // 12 SYSCALL_UNLINK
    sys_rename,   // 13 SYSCALL_RENAME
    sys_sleep_ns, // 14 SYSCALL_SLEEP_NS
    sys_poll,     // 15 SYSCALL_POLL
    NULL,         // 16
    NULL,              // 17 SYSCALL_MKFIFO
    sys_thread_create, // 18 SYSCALL_THREAD_CREATE
    sys_thread_exit,   // 19 SYSCALL_THREAD_EXIT
    sys_mutex_create,  // 20 SYSCALL_MUTEX_CREATE
    sys_mutex_lock,    // 21 SYSCALL_MUTEX_LOCK
    sys_mutex_trylock, // 22 SYSCALL_MUTEX_TRYLOCK
    sys_mutex_unlock,  // 23 SYSCALL_MUTEX_UNLOCK
    sys_mutex_destroy, // 24 SYSCALL_MUTEX_DESTROY
    sys_sem_create,    // 25 SYSCALL_SEM_CREATE
    sys_sem_wait,      // 26 SYSCALL_SEM_WAIT
    sys_sem_trywait,   // 27 SYSCALL_SEM_TRYWIT
    sys_sem_post,      // 28 SYSCALL_SEM_POST
    sys_sem_destroy,   // 29 SYSCALL_SEM_DESTROY
    sys_sem_get_count, // 30 SYSCALL_SEM_GET_COUNT
    sys_mutex_lock_ns,       // 31 SYSCALL_MUTEX_LOCK_NS
    sys_sem_wait_ns,         // 32 SYSCALL_SEM_WAIT_NS
    sys_sync_create_named,   // 33 SYSCALL_SYNC_CREATE_NAMED
    sys_sync_open_named,     // 34 SYSCALL_SYNC_OPEN_NAMED
    sys_sync_close,          // 35 SYSCALL_SYNC_CLOSE
    sys_mq_send,             // 36 SYSCALL_MQ_SEND
    sys_mq_recv,             // 37 SYSCALL_MQ_RECV
    sys_mq_get_count,        // 38 SYSCALL_MQ_GET_COUNT
    sys_sync_get_refcount,   // 39 SYSCALL_SYNC_GET_REFCOUNT
};

/* ================================================================
 * 系统调用分发
 * ================================================================ */

void syscall_entry(entry_frame_t *entry)
{
    /* syscall number is in r5 */
    umword_t nr = entry->regs[SC_REG5];
    long ret = -ENOSYS;
    thread_t *cur = thread_get_current();

    /*
     * 标记当前线程正在执行系统调用。
     * 若在此处被 PendSV 抢占，schde_to 检测到 in_syscall > 0
     * 将跳过重定向，让线程完成 syscall 后在下方安全点处理。
     */
    if (cur)
        cur->in_syscall = 1;

    if (nr < ARRARY_LEN(syscall_table) && syscall_table[nr])
    {
        ret = syscall_table[nr](entry);
    }

    /* 返回值写入 r0 */
    entry->ef_hard.rg0[0] = (umword_t)ret;

    /* ================================================================
     * Post-syscall 延迟回调检查
     *
     * 此时 syscall handler 已执行完毕，返回值已写入 ef_hard.rg0[0]，
     * 处于特权 Thread 模式。若回调调用 thread_exit_arch() 则永不返回；
     * 若回调返回，正常走 syscall_exit → svc 1 → syscall_ret_user 路径。
     * ================================================================ */
    if (cur && cur->deferred_cb)
    {
        thread_deferred_cb_t cb = cur->deferred_cb;
        cur->deferred_cb = NULL;
        _dmb(ish);
        cb(cur);
    }

    /* 离开系统调用：允许 PendSV 重定向路径再次生效 */
    if (cur)
        cur->in_syscall = 0;
}