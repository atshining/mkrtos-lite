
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
#include <condvar.h>
#include <rwlock.h>
#include <sync_name.h>
#include <ref.h>
#include <task.h>
#include <uaccess.h>
#include <app.h>
#include <thread.h>
#include <wait.h>
#include <cpulock.h>
#include <time.h>
#include <posix_timer.h>
#include <shm.h>
#if IS_ENABLED(CONFIG_KLOG)
#include <klog.h>
#endif
#if IS_ENABLED(CONFIG_RTC)
#include <rtc.h>
#include <arch.h>
#endif
#if IS_ENABLED(CONFIG_SIGNAL)
#include <signal.h>
#endif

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

    if (mk_access_str_ok(path, MK_VFS_MOUNT_PATH_MAX) < 0)
        return -EFAULT;

    return mk_vfs_open(path, flags);
}

static long sys_close(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    return mk_vfs_close(fd);
}

static long sys_read(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    uint8_t *buf = (uint8_t *)(umword_t)SYSCALL_ARG1(entry);
    size_t len = (size_t)SYSCALL_ARG2(entry);

    if (mk_access_ok(VERIFY_WRITE, buf, len))
        return -EFAULT;

    return mk_vfs_read(fd, buf, len);
}

static long sys_write(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    const uint8_t *buf = (const uint8_t *)(umword_t)SYSCALL_ARG1(entry);
    size_t len = (size_t)SYSCALL_ARG2(entry);

    if (mk_access_ok(VERIFY_READ, buf, len))
        return -EFAULT;

    return mk_vfs_write(fd, buf, len);
}

static long sys_lseek(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    off_t offset = (off_t)SYSCALL_ARG1(entry);
    int whence = (int)SYSCALL_ARG2(entry);
    return mk_vfs_lseek(fd, offset, whence);
}

static long sys_ioctl(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    int cmd = (int)SYSCALL_ARG1(entry);
    void *arg = (void *)(umword_t)SYSCALL_ARG2(entry);
    return mk_vfs_ioctl(fd, cmd, arg);
}

static long sys_stat(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    struct stat *buf = (struct stat *)(umword_t)SYSCALL_ARG1(entry);

    if (mk_access_str_ok(path, MK_VFS_MOUNT_PATH_MAX) < 0)
        return -EFAULT;
    if (mk_access_ok(VERIFY_WRITE, buf, sizeof(struct stat)))
        return -EFAULT;

    return mk_vfs_stat(path, buf);
}

static long sys_fstat(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    struct stat *buf = (struct stat *)(umword_t)SYSCALL_ARG1(entry);

    if (mk_access_ok(VERIFY_WRITE, buf, sizeof(struct stat)))
        return -EFAULT;

    return mk_vfs_fstat(fd, buf);
}

static long sys_lstat(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    struct stat *buf = (struct stat *)(umword_t)SYSCALL_ARG1(entry);

    if (mk_access_str_ok(path, MK_VFS_MOUNT_PATH_MAX) < 0)
        return -EFAULT;
    if (mk_access_ok(VERIFY_WRITE, buf, sizeof(struct stat)))
        return -EFAULT;

    return mk_vfs_stat(path, buf);
}

static long sys_mkdir(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);

    if (mk_access_str_ok(path, MK_VFS_MOUNT_PATH_MAX) < 0)
        return -EFAULT;

    return mk_vfs_mkdir(path);
}

static long sys_rmdir(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);

    if (mk_access_str_ok(path, MK_VFS_MOUNT_PATH_MAX) < 0)
        return -EFAULT;

    return mk_vfs_rmdir(path);
}

static long sys_unlink(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);

    if (mk_access_str_ok(path, MK_VFS_MOUNT_PATH_MAX) < 0)
        return -EFAULT;

    return mk_vfs_unlink(path);
}

static long sys_rename(entry_frame_t *entry)
{
    const char *oldpath = (const char *)(umword_t)SYSCALL_ARG0(entry);
    const char *newpath = (const char *)(umword_t)SYSCALL_ARG1(entry);

    if (mk_access_str_ok(oldpath, MK_VFS_MOUNT_PATH_MAX) < 0)
        return -EFAULT;
    if (mk_access_str_ok(newpath, MK_VFS_MOUNT_PATH_MAX) < 0)
        return -EFAULT;

    return mk_vfs_rename(oldpath, newpath);
}

static long sys_poll(entry_frame_t *entry)
{
    struct pollfd *fds = (struct pollfd *)(umword_t)SYSCALL_ARG0(entry);
    nfds_t nfds = (nfds_t)SYSCALL_ARG1(entry);
    int timeout_ms = (int)SYSCALL_ARG2(entry);

    if (nfds > 0)
    {
        if ((size_t)nfds > (size_t)(-1) / sizeof(struct pollfd))
            return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, fds, nfds * sizeof(struct pollfd)))
            return -EFAULT;
    }

    /* VFS poll 统一处理 VFS fd 和 socket fd (socket 已集成到 VFS fd 表) */
    return mk_vfs_poll(fds, nfds, timeout_ms);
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
 * mk_mutex_lock()/mk_sem_wait() 现在将 ms 转为 ns 后直接调用对应的
 * _ns 变体 (31/32)，消除不必要的 ms→ns→ms→ns 双重转换。
 * ================================================================ */

static long sys_mutex_create(entry_frame_t *entry)
{
    int type = (int)SYSCALL_ARG0(entry);  // 0=NORMAL, 1=RECURSIVE, 2=ERRORCHECK
    mk_task_t *task = mk_task_get_current();
    mk_mutex_t *mutex;
    int handle;

    mutex = mk_mutex_create_typed(type);
    if (!mutex)
        return -ENOMEM;

    handle = mk_task_sync_alloc(task, &mutex->kobj);
    if (handle < 0)
    {
        /* 仅从全局列表移除即释放内存，无需 mk_mutex_destroy：
         * 对象刚创建，无等待者，无需 wakeup + mk_thread_schedule */
        mk_kobject_list_remove(&mutex->kobj);
        return handle;
    }

    return handle;
}

/**
 * @brief [保留] 毫秒超时互斥锁 — 用户态已不再调用，保留仅用于 ABI 兼容
 *
 * 用户态 mk_mutex_lock() 现在将 ms 转换为 ns 后调用 sys_mutex_lock_ns (31)，
 * 消除了用户态 ms → 内核 ms → 内核 ns 的双重转换。
 */
static long sys_mutex_lock(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    umword_t timeout_ms = SYSCALL_ARG1(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_mutex_t *mutex;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_MUTEX_KOBJ_TYPE)
        return -EINVAL;

    mutex = container_of(kobj, mk_mutex_t, kobj);

    if (timeout_ms == MK_WAIT_FOREVER)
        return mk_mutex_lock(mutex);
    else
        return mk_mutex_lock_timeout(mutex, timeout_ms);
}

static long sys_mutex_trylock(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_mutex_t *mutex;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_MUTEX_KOBJ_TYPE)
        return -EINVAL;

    mutex = container_of(kobj, mk_mutex_t, kobj);
    return mk_mutex_trylock(mutex);
}

static long sys_mutex_unlock(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_mutex_t *mutex;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_MUTEX_KOBJ_TYPE)
        return -EINVAL;

    mutex = container_of(kobj, mk_mutex_t, kobj);
    return mk_mutex_unlock(mutex);
}

static long sys_mutex_destroy(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_mutex_t *mutex;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_MUTEX_KOBJ_TYPE)
        return -EINVAL;

    mutex = container_of(kobj, mk_mutex_t, kobj);

    /* 先解除名称绑定（若有），防止悬空命名 */
    mk_sync_name_unregister_for_kobj(kobj);

    /* 先从 task 的 handle 表移除（减 task 引用），再销毁内核对象 */
    mk_task_sync_free(task, handle);
    mk_mutex_destroy(mutex);

    return 0;
}

static long sys_sem_create(entry_frame_t *entry)
{
    int initial_count = (int)SYSCALL_ARG0(entry);
    int max_count = (int)SYSCALL_ARG1(entry);
    mk_task_t *task = mk_task_get_current();
    mk_semaphore_t *sem;
    int handle;


    sem = mk_sem_create(initial_count, max_count);
    if (!sem)
        return -ENOMEM;

    handle = mk_task_sync_alloc(task, &sem->kobj);
    if (handle < 0)
    {
        /* 仅从全局列表移除即释放内存，无需 mk_sem_destroy：
         * 对象刚创建，无等待者，无需 wakeup + mk_thread_schedule */
        mk_kobject_list_remove(&sem->kobj);
        return handle;
    }

    return handle;
}

/**
 * @brief [保留] 毫秒超时信号量 — 用户态已不再调用，保留仅用于 ABI 兼容
 *
 * 用户态 mk_sem_wait() 现在将 ms 转换为 ns 后调用 sys_sem_wait_ns (32)，
 * 消除了用户态 ms → 内核 ms → 内核 ns 的双重转换。
 */
static long sys_sem_wait(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    umword_t timeout_ms = SYSCALL_ARG1(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_semaphore_t *sem;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, mk_semaphore_t, kobj);

    if (timeout_ms == MK_WAIT_FOREVER)
        return mk_sem_wait(sem);
    else
        return mk_sem_wait_timeout(sem, timeout_ms);
}

static long sys_sem_trywait(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_semaphore_t *sem;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, mk_semaphore_t, kobj);
    return mk_sem_trywait(sem);
}

static long sys_sem_post(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_semaphore_t *sem;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, mk_semaphore_t, kobj);
    return mk_sem_post(sem);
}

static long sys_sem_destroy(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_semaphore_t *sem;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, mk_semaphore_t, kobj);

    /* 先解除名称绑定（若有），防止悬空命名 */
    mk_sync_name_unregister_for_kobj(kobj);

    /* 先从 task 的 handle 表移除，再销毁内核对象 */
    mk_task_sync_free(task, handle);
    mk_sem_destroy(sem);

    return 0;
}

static long sys_sem_get_count(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_semaphore_t *sem;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, mk_semaphore_t, kobj);
    return mk_sem_get_count(sem);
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
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_mutex_t *mutex;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_MUTEX_KOBJ_TYPE)
        return -EINVAL;

    mutex = container_of(kobj, mk_mutex_t, kobj);
    return mk_mutex_lock_timeout_ns(mutex, timeout_ns);
}

static long sys_sem_wait_ns(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG1(entry)
                        | ((uint64_t)SYSCALL_ARG2(entry) << 32);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_semaphore_t *sem;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_SEMAPHORE_KOBJ_TYPE)
        return -EINVAL;

    sem = container_of(kobj, mk_semaphore_t, kobj);
    return mk_sem_wait_timeout_ns(sem, timeout_ns);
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
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj = NULL;
    bool_t existed = FALSE;
    int handle;

    if (!name)
        return -EINVAL;
    if (mk_access_str_ok(name, MK_SYNC_NAME_MAX_LEN) < 0)
        return -EFAULT;

    switch (type) {
    case 0: { /* mutex */
        mk_mutex_t *m = mk_mutex_create_named(name, &existed);
        if (!m)
            return -ENOMEM;
        kobj = &m->kobj;
        break;
    }
    case 1: { /* semaphore */
        mk_semaphore_t *s = mk_sem_create_named(name, arg1, arg2, &existed);
        if (!s)
            return -ENOMEM;
        kobj = &s->kobj;
        break;
    }
    case 2: { /* message queue */
        mk_message_queue_t *q = mk_mq_create_named(name, (size_t)arg1,
                                              (size_t)arg2, &existed);
        if (!q)
            return -ENOMEM;
        kobj = &q->kobj;
        break;
    }
#if IS_ENABLED(CONFIG_CONDVAR)
    case 3: { /* condvar */
        mk_condvar_t *cv = mk_condvar_create_named(name, &existed);
        if (!cv)
            return -ENOMEM;
        kobj = &cv->kobj;
        break;
    }
#endif
#if IS_ENABLED(CONFIG_RWLOCK)
    case 4: { /* rwlock */
        mk_rwlock_t *rw = mk_rwlock_create_named(name, &existed);
        if (!rw)
            return -ENOMEM;
        kobj = &rw->kobj;
        break;
    }
#endif
    default:
        return -EINVAL;
    }

    handle = mk_task_sync_alloc(task, kobj);

    /*
     * 释放对象创建/查找时获取的临时引用：
     * - 已存在：释放 mk_sync_name_lookup 的 lookup 引用
     * - 新创建：已通过 mk_kobject_list_add 持有引用，无需额外释放
     */
    if (existed)
    {
        mk_kobject_release_dec_and_check(kobj);
    }

    if (handle < 0)
    {
        /*
         * alloc 失败时的清理策略：
         * - 已存在：lookup 引用已在上面释放，无需额外清理
         * - 新创建：移除名称注册 + 全局列表条目
         */
        if (!existed)
        {
            mk_sync_name_unregister_for_kobj(kobj);
            mk_kobject_list_remove(kobj);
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
    mk_task_t *task = mk_task_get_current();
    enum mk_knl_obj_type ktype;
    mk_kobject_t *kobj;
    int handle;

    if (!name)
        return -EINVAL;
    if (mk_access_str_ok(name, MK_SYNC_NAME_MAX_LEN) < 0)
        return -EFAULT;

    switch (type) {
    case 0: ktype = MK_MUTEX_KOBJ_TYPE;        break;
    case 1: ktype = MK_SEMAPHORE_KOBJ_TYPE;    break;
    case 2: ktype = MK_MESSAGE_QUEUE_KOBJ_TYPE;break;
#if IS_ENABLED(CONFIG_CONDVAR)
    case 3: ktype = MK_CONDVAR_KOBJ_TYPE;      break;
#endif
#if IS_ENABLED(CONFIG_RWLOCK)
    case 4: ktype = MK_RWLOCK_KOBJ_TYPE;       break;
#endif
    default: return -EINVAL;
    }

    kobj = mk_sync_name_lookup(name, ktype);
    if (!kobj)
        return -ENOENT;

    handle = mk_task_sync_alloc(task, kobj);

    /* 释放 mk_sync_name_lookup 获取的引用，无论 alloc 成功与否 */
    mk_kobject_release_dec_and_check(kobj);

    if (handle < 0)
        return handle;

    return handle;
}

/**
 * @brief 释放同步对象 handle（优雅释放，不销毁底层对象）
 */
static long sys_sync_close(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();

    return mk_sync_close(task, handle);
}

/**
 * @brief 查询同步对象引用计数
 */
static long sys_sync_get_refcount(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj)
        return -EINVAL;

    return (long)mk_ref_counter_val(&kobj->inc);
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
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_message_queue_t *mq;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_MESSAGE_QUEUE_KOBJ_TYPE)
        return -EINVAL;

    mq = container_of(kobj, mk_message_queue_t, kobj);

    if (mk_access_ok(VERIFY_READ, data, mq->msg_size))
        return -EFAULT;

    return mk_mq_send_timeout_ns(mq, data, timeout_ns);
}

static long sys_mq_recv(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    void *buf = (void *)(umword_t)SYSCALL_ARG1(entry);
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG2(entry)
                        | ((uint64_t)SYSCALL_ARG3(entry) << 32);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_message_queue_t *mq;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_MESSAGE_QUEUE_KOBJ_TYPE)
        return -EINVAL;

    mq = container_of(kobj, mk_message_queue_t, kobj);

    if (mk_access_ok(VERIFY_WRITE, buf, mq->msg_size))
        return -EFAULT;

    ssize_t ret = mk_mq_recv_timeout_ns(mq, buf, timeout_ns);
    return (long)ret;
}

static long sys_mq_get_count(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_message_queue_t *mq;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_MESSAGE_QUEUE_KOBJ_TYPE)
        return -EINVAL;

    mq = container_of(kobj, mk_message_queue_t, kobj);
    return (long)mk_mq_get_count(mq);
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
 * 基于高精度 mk_schedule_timeout_ns，精度为纳秒级。
 *
 * @param timeout_ns 挂起纳秒数，0 = 立即返回，MK_WAIT_FOREVER_NS = 永久等待
 * @return >0 被提前唤醒（剩余纳秒），0 超时到期，<0 异常唤醒
 */
static long sys_sleep_ns(entry_frame_t *entry)
{
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG0(entry)
                        | ((uint64_t)SYSCALL_ARG1(entry) << 32);

    return (long)mk_schedule_timeout_ns(timeout_ns);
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
    mk_task_t *tk;
    mk_thread_t *cur, *th;
    umword_t ram_base;
    int prio;
    entry_frame_t *ef;

    /* 参数校验 */
    if (!stack || stack_size < 256)
        return -EINVAL;

    if (mk_access_ok(VERIFY_WRITE, stack, stack_size))
        return -EFAULT;
    if (mk_access_ok(VERIFY_READ, entry_pc, 1))
        return -EFAULT;

    tk  = mk_task_get_current();
    cur = mk_thread_get_current();

    ram_base = (umword_t)tk->mem.usp_ram;
    if (!ram_base)
        return -ENOTSUP;

    prio = mk_thread_get_prio(cur);

    /*
     * 用户态线程的内核栈仅用于 syscall/异常处理。
     * 用户栈（调用者预分配）才是主要执行栈。
     *
     * 注意：此处使用 THREAD_KNL_STACK_SIZE 而非硬编码值。
     * condvar_wait 的深层调用链（SVC → syscall_entry →
     * condvar_wait_inner → mk_schedule_timeout_ns → PendSV →
     * schde_to → mpu_switch_to）在内核栈上的累计深度可能超过 2KB，
     * 导致内核栈溢出并破坏相邻堆内存（如其他线程的 TCB），
     * 表现为偶发 MemManage 故障（PC=0，栈溢出）。
     */
    th = mk_thread_create(THREAD_KNL_STACK_SIZE, prio);
    if (!th)
        return -ENOMEM;

    mk_task_attach_thread(tk, th);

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

    /*
     * 记录用户栈精确边界，用于：
     * 1. CmBacktrace 栈溢出检测（get_cur_thread_stack_info）
     * 2. 硬件栈边界 (PSPLIM) — 防止栈溢出破坏相邻 TCB
     */
    th->usp_stack_low  = stack;
    th->usp_stack_size = stack_size;

    /* TLS 槽由 schde_to 在上下文切换时写入 */
    th->pthread_ptr = arg;

    /* 为线程创建 join 信号量（pthread join 使用） */
    th->join_sem = mk_sem_create(0, 1);
    if (!th->join_sem) {
        mk_kobject_list_remove(&th->kobj);
        return -ENOMEM;
    }

    mk_thread_run(th);

    return (long)th->tid;
}

/**
 * @brief 退出当前线程
 *
 * 若当前线程为主线程（usp_bottom != NULL），通过 mk_thread_delete
 * 删除 task 中所有其他线程，确保 task 关闭时无残留线程。
 * 最后调用 mk_thread_delete(self) 退出自身，永不返回。
 */
/**
 * @brief exit — 终止当前 task 并回收所有资源
 *
 * 直接委托 mk_task_kill：杀死 task 中所有线程（包括自身），
 * 触发异步回收链（zombie → thread_release → task_release）。
 *
 * 从任意线程调用均可终止整个 task，无需区分主/子线程。
 */
static long sys_exit(entry_frame_t *entry)
{
    (void)entry;
    mk_task_t *tk = mk_thread_get_current()->tk;
    if (!tk)
        return -EINVAL;
    mk_printkln("[exit] pid=%d exiting", tk->pid);
    mk_task_kill(tk);
    __builtin_unreachable();
}

/**
 * @brief 线程退出系统调用
 *
 * - 主线程 (usp_bottom != NULL): 委托 sys_exit 终止整个 task
 * - 非主线程: 仅调用 mk_thread_delete 退出自身
 */
static long sys_thread_exit(entry_frame_t *entry)
{
    mk_thread_t *cur = mk_thread_get_current();

    if (cur->usp_bottom != NULL)
        return sys_exit(entry);

    mk_thread_delete(cur);
    __builtin_unreachable();
}

/* ================================================================
 * pthread 扩展系统调用
 * ================================================================ */

/**
 * @brief pthread_join — 等待目标线程退出
 *
 * @param arg0 tid
 * @param arg1/arg2 timeout_ns (lo/hi)
 * @return 0 成功，<0 负 errno
 */
static long sys_thread_join(entry_frame_t *entry)
{
    int tid = (int)SYSCALL_ARG0(entry);
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG1(entry)
                        | ((uint64_t)SYSCALL_ARG2(entry) << 32);
    mk_thread_t *target;
    mk_semaphore_t *sem;
    int ret;

    target = mk_thread_find_by_tid(tid);
    if (!target)
        /* 线程已彻底回收 (TID 已释放): 必然已退出, 返回成功 */
        return 0;

    /* 若目标已死, 无论是否 detached 都返回成功 */
    if (target->status & MK_THREAD_DEAD) {
        mk_kobject_release_dec_and_check(&target->kobj);
        return 0;
    }

    if (target->detachstate == 1) {  /* 存活中的 detached 线程不可 join */
        mk_kobject_release_dec_and_check(&target->kobj);
        return -EINVAL;
    }

    sem = target->join_sem;
    if (!sem) {
        mk_kobject_release_dec_and_check(&target->kobj);
        return -EINVAL;
    }

    /*
     * 阻塞前释放线程引用：目标线程退出后 idle 才能正常回收
     * 并 post join_sem。sem 本身由目标线程在 thread_release 中
     * destroy，但 mk_sem_wait_timeout_ns 在 post 之后返回，
     * 不存在 use-after-free。
     */
    mk_kobject_release_dec_and_check(&target->kobj);
    target = NULL;

    /* 阻塞等待目标退出 */
    ret = mk_sem_wait_timeout_ns(sem, timeout_ns);
    return ret;
}

/**
 * @brief pthread_detach — 分离线程
 */
static long sys_thread_detach(entry_frame_t *entry)
{
    int tid = (int)SYSCALL_ARG0(entry);
    mk_thread_t *target;
    mword_t status;
    mk_semaphore_t *sem_to_destroy = NULL;

    target = mk_thread_find_by_tid(tid);
    if (!target)
        return -ESRCH;

    /* cpulock 保护 detachstate/join_sem 的 check-and-set,
     * 防止与 thread_release 中的 mk_sem_post/mk_sem_destroy 竞态 */
    status = mk_cpulock_lock();

    if (target->detachstate == 1) {
        mk_cpulock_set(status);
        mk_kobject_release_dec_and_check(&target->kobj);
        return -EINVAL;
    }

    target->detachstate = 1;

    if (target->join_sem) {
        sem_to_destroy = target->join_sem;
        target->join_sem = NULL;
    }

    mk_cpulock_set(status);

    /* 锁外销毁 (mk_sem_destroy 内部可能 mk_thread_schedule) */
    if (sem_to_destroy)
        mk_sem_destroy(sem_to_destroy);

    mk_kobject_release_dec_and_check(&target->kobj);
    return 0;
}

/**
 * @brief pthread_self — 返回当前线程 TID
 */
static long sys_thread_self(entry_frame_t *entry)
{
    (void)entry;
    return (long)mk_thread_get_current()->tid;
}

/**
 * @brief 设置线程的 pthread_ptr
 *
 * @param arg0 tid (0=自身)
 * @param arg1 pthread_ptr
 */
static long sys_tls_set_pthread(entry_frame_t *entry)
{
    int tid = (int)SYSCALL_ARG0(entry);
    void *pthread_ptr = (void *)(umword_t)SYSCALL_ARG1(entry);
    mk_thread_t *target;
    int took_ref = 0;

    if (tid == 0) {
        target = mk_thread_get_current();
    } else {
        target = mk_thread_find_by_tid(tid);
        took_ref = 1;
    }

    if (!target)
        return -ESRCH;

    target->pthread_ptr = pthread_ptr;

    if (took_ref)
        mk_kobject_release_dec_and_check(&target->kobj);
    return 0;
}

/**
 * @brief 获取线程的 pthread_ptr
 *
 * @param arg0 tid (0=自身)
 * @return pthread_ptr (umword_t)
 */
static long sys_tls_get_pthread(entry_frame_t *entry)
{
    int tid = (int)SYSCALL_ARG0(entry);
    mk_thread_t *target;
    int took_ref = 0;
    long ret;

    if (tid == 0) {
        target = mk_thread_get_current();
    } else {
        target = mk_thread_find_by_tid(tid);
        took_ref = 1;
    }

    if (!target)
        return -ESRCH;

    ret = (long)(umword_t)target->pthread_ptr;

    if (took_ref)
        mk_kobject_release_dec_and_check(&target->kobj);
    return ret;
}

/**
 * @brief pthread_cancel — 请求取消目标线程
 */
static long sys_thread_cancel(entry_frame_t *entry)
{
    int tid = (int)SYSCALL_ARG0(entry);
    mk_thread_t *target;

    target = mk_thread_find_by_tid(tid);
    if (!target)
        return -ESRCH;

    /* 设置取消请求标志 */
    target->cancel_requested = 1;

    /* 强制唤醒目标线程 (mk_thread_force_wakeup 始终调用
     * __thread_wakeup_common 摘除 wait_node，无论目标是否 SUSPEND) */
    mk_thread_force_wakeup(target);

    mk_kobject_release_dec_and_check(&target->kobj);
    return 0;
}

/**
 * @brief 设置线程优先级
 */
static long sys_thread_set_prio(entry_frame_t *entry)
{
    int tid = (int)SYSCALL_ARG0(entry);
    int prio = (int)SYSCALL_ARG1(entry);
    mk_thread_t *target;
    int took_ref = 0;
    int ret;

    if (tid == 0) {
        target = mk_thread_get_current();
    } else {
        target = mk_thread_find_by_tid(tid);
        took_ref = 1;
    }

    if (!target)
        return -ESRCH;

    ret = mk_thread_change_prio(target, prio);

    if (took_ref)
        mk_kobject_release_dec_and_check(&target->kobj);
    return ret;
}

/**
 * @brief 注册用户态 TLS 槽地址 — task 级, 由 pthread 库初始化时调用
 *
 * 内核在 schde_to 中将当前线程的 pthread_ptr 写入此地址,
 * 实现零 syscall 的 __pthread_self_internal().
 */
static long sys_tls_register_slot(entry_frame_t *entry)
{
    void *slot_addr = (void *)(umword_t)SYSCALL_ARG0(entry);
    mk_task_t *tk = mk_task_get_current();

    if (!slot_addr || !tk)
        return -EINVAL;

    if (!tk->mem.usp_ram)
        return -ENOTSUP;

    if (mk_access_ok(VERIFY_WRITE, slot_addr, sizeof(umword_t)))
        return -EFAULT;

    tk->tls_header_addr = (umword_t)slot_addr;
    return 0;
}

/* ================================================================
 * RTC 时间系统调用 (需要 CONFIG_RTC)
 * ================================================================ */

#if IS_ENABLED(CONFIG_RTC)

/**
 * @brief epoch↔date 转换: mk_rtc_time_t → Unix 时间戳 (秒)
 *
 * 移植自 musl libc 1.2.6 — __tm_to_secs.c。
 * 注意: mk_rtc_time_t 的 tm_mon 是 1-12，而 musl 的 struct tm 是 0-11。
 */
long long rtc_to_epoch(const mk_rtc_time_t *rt)
{
    int is_leap;
    long long year = (long long)rt->tm_year; /* tm_year = year - 1900 (musl 原生格式) */
    int mon = (int)rt->tm_mon - 1; /* 1-12 → 0-11 */

    /* 处理月份溢出 (允许 mon >= 12) */
    if (mon >= 12 || mon < 0) {
        int adj = mon / 12;
        mon %= 12;
        if (mon < 0) { adj--; mon += 12; }
        year += adj;
    }

    /* __year_to_secs: 年份 → 从 UNIX epoch 起秒数 */
    long long t;
    {
        long long y = year;
        int leaps;
        /* 快速路径: year 在 1902..2038 内 */
        if (y - 2ULL <= 136) {
            leaps = (int)((y - 68) >> 2);
            if (!((int)(y - 68) & 3)) { leaps--; is_leap = 1; }
            else is_leap = 0;
            t = 31536000LL * (y - 70) + 86400LL * leaps;
        } else {
            int cycles, centuries, rem;
            cycles = (int)((y - 100) / 400);
            rem = (int)((y - 100) % 400);
            if (rem < 0) { cycles--; rem += 400; }
            if (!rem) {
                is_leap = 1; centuries = 0; leaps = 0;
            } else {
                if (rem >= 200) {
                    if (rem >= 300) { centuries = 3; rem -= 300; }
                    else { centuries = 2; rem -= 200; }
                } else {
                    if (rem >= 100) { centuries = 1; rem -= 100; }
                    else centuries = 0;
                }
                if (!rem) { is_leap = 0; leaps = 0; }
                else { leaps = rem / 4; rem %= 4; is_leap = !rem; }
            }
            leaps += 97 * cycles + 24 * centuries - is_leap;
            t = (y - 100) * 31536000LL + (long long)leaps * 86400LL + 946684800LL + 86400LL;
        }
    }

    /* __month_to_secs: 月份 → 年内累计秒数 */
    {
        static const int secs_through_month[] = {
            0, 31*86400, 59*86400, 90*86400,
            120*86400, 151*86400, 181*86400, 212*86400,
            243*86400, 273*86400, 304*86400, 334*86400 };
        t += secs_through_month[mon];
        if (is_leap && mon >= 2) t += 86400;
    }

    t += 86400LL * ((long long)rt->tm_mday - 1);
    t += 3600LL * (long long)rt->tm_hour;
    t += 60LL * (long long)rt->tm_min;
    t += (long long)rt->tm_sec;

    return t;
}

/**
 * @brief epoch↔date 转换: Unix 时间戳 → mk_rtc_time_t
 *
 * 移植自 musl libc 1.2.6 — __secs_to_tm.c。
 * 注意: mk_rtc_time_t 的 tm_mon 是 1-12，而 musl 的 struct tm 是 0-11。
 */
int epoch_to_rtc(long long t, mk_rtc_time_t *rt)
{
    /* 2000-03-01 (mod 400 year, immediately after feb29) */
#define LEAPOCH (946684800LL + 86400LL * (31 + 29))
#define DAYS_PER_400Y (365 * 400 + 97)
#define DAYS_PER_100Y (365 * 100 + 24)
#define DAYS_PER_4Y   (365 * 4 + 1)

    long long days, secs, years;
    int remdays, remsecs, remyears;
    int qc_cycles, c_cycles, q_cycles;
    int months, wday, yday, leap;
    static const char days_in_month[] = {31,30,31,30,31,31,30,31,30,31,31,29};

    /* 溢出检测 — 年份超出 int 范围 */
    if (t < (long long)(-2147483647 - 1) / 31622400LL * 31622400LL ||
        t > 2147483647LL / 31622400LL * 31622400LL)
        return -1;

    secs = t - LEAPOCH;
    days = secs / 86400;
    remsecs = (int)(secs % 86400);
    if (remsecs < 0) { remsecs += 86400; days--; }

    wday = (int)((3 + days) % 7);
    if (wday < 0) wday += 7;

    qc_cycles = (int)(days / DAYS_PER_400Y);
    remdays = (int)(days % DAYS_PER_400Y);
    if (remdays < 0) { remdays += DAYS_PER_400Y; qc_cycles--; }

    c_cycles = remdays / DAYS_PER_100Y;
    if (c_cycles == 4) c_cycles--;
    remdays -= c_cycles * DAYS_PER_100Y;

    q_cycles = remdays / DAYS_PER_4Y;
    if (q_cycles == 25) q_cycles--;
    remdays -= q_cycles * DAYS_PER_4Y;

    remyears = remdays / 365;
    if (remyears == 4) remyears--;
    remdays -= remyears * 365;

    leap = !remyears && (q_cycles || !c_cycles);
    yday = remdays + 31 + 28 + leap;
    if (yday >= 365 + leap) yday -= 365 + leap;

    years = remyears + 4LL * q_cycles + 100LL * c_cycles + 400LL * qc_cycles;

    for (months = 0; days_in_month[months] <= remdays; months++)
        remdays -= days_in_month[months];

    if (months >= 10) { months -= 12; years++; }

    /* 溢出检测 */
    if (years + 100 > 2147483647 || years + 100 < -2147483647 - 1)
        return -1;

    rt->tm_year = (uint8_t)(years + 100);       /* year - 1900 */
    rt->tm_mon  = (uint8_t)(months + 3);        /* musl 0-based → mk_rtc_time_t 1-based (+1) */
    rt->tm_mday = (uint8_t)(remdays + 1);
    rt->tm_wday = (uint8_t)wday;
    rt->tm_hour = (uint8_t)(remsecs / 3600);
    rt->tm_min  = (uint8_t)(remsecs / 60 % 60);
    rt->tm_sec  = (uint8_t)(remsecs % 60);

#undef LEAPOCH
#undef DAYS_PER_400Y
#undef DAYS_PER_100Y
#undef DAYS_PER_4Y
    return 0;
}

/**
 * @brief sys_clock_gettime — 获取时钟时间
 *
 * arg0: clock_id (CLOCK_REALTIME=0, CLOCK_MONOTONIC=1)
 * arg1: struct timespec *ts
 */
static long sys_clock_gettime(entry_frame_t *entry)
{
    int clk_id = (int)SYSCALL_ARG0(entry);
    struct timespec *ts = (struct timespec *)(umword_t)SYSCALL_ARG1(entry);

    if (mk_access_ok(VERIFY_WRITE, ts, sizeof(struct timespec)))
        return -EFAULT;

    if (clk_id == CLOCK_REALTIME)
    {
        mk_rtc_time_t rt;
        int ret = rtc_read_time(&rt);
        if (ret < 0)
            return ret;

        long long epoch = rtc_to_epoch(&rt);
        ts->tv_sec  = (long)epoch;
        ts->tv_nsec = 0;
        return 0;
    }
    else if (clk_id == CLOCK_MONOTONIC)
    {
        uint64_t ns = mk_time_now_ns();
        ts->tv_sec  = (long)(ns / 1000000000ULL);
        ts->tv_nsec = (long)(ns % 1000000000ULL);
        return 0;
    }

    return -EINVAL;
}

/**
 * @brief sys_clock_settime — 设置时钟时间
 *
 * arg0: clock_id (仅 CLOCK_REALTIME=0)
 * arg1: const struct timespec *ts
 */
static long sys_clock_settime(entry_frame_t *entry)
{
    int clk_id = (int)SYSCALL_ARG0(entry);
    const struct timespec *ts = (const struct timespec *)(umword_t)SYSCALL_ARG1(entry);

    if (mk_access_ok(VERIFY_READ, ts, sizeof(struct timespec)))
        return -EFAULT;

    if (clk_id != CLOCK_REALTIME)
        return -EINVAL;

    /* 时间戳合法性检查 */
    if (ts->tv_sec < 0 || ts->tv_nsec < 0 || ts->tv_nsec >= 1000000000L)
        return -EINVAL;

    mk_rtc_time_t rt;
    if (epoch_to_rtc((long long)ts->tv_sec, &rt) != 0)
        return -EINVAL;

    return rtc_write_time(&rt);
}

#endif /* CONFIG_RTC */

/* ================================================================
 * POSIX 定时器系统调用
 * ================================================================ */

/**
 * @brief sys_timer_create — 创建 POSIX 定时器
 *
 * arg0: clock_id (CLOCK_REALTIME=0, CLOCK_MONOTONIC=1)
 * @return >=0 handle，<0 负 errno
 */
static long sys_timer_create(entry_frame_t *entry)
{
    int clock_id = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_posix_timer_t *pt;
    int handle;

    pt = mk_posix_timer_create(clock_id);
    if (!pt)
        return -EINVAL;

    handle = mk_task_sync_alloc(task, &pt->kobj);
    if (handle < 0)
    {
        /* 句柄表满: 清理定时器 */
        mk_kobject_list_remove(&pt->kobj);
        return handle;
    }

    return handle;
}

/**
 * @brief sys_timer_settime — 设置/武装定时器
 *
 * arg0: handle
 * arg1: flags (0 或 MK_TIMER_ABSTIME)
 * arg2: const struct itimerspec *value
 * arg3: struct itimerspec *ovalue (可为 NULL)
 */
static long sys_timer_settime(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    int flags = (int)SYSCALL_ARG1(entry);
    const struct itimerspec *value = (const struct itimerspec *)(umword_t)SYSCALL_ARG2(entry);
    struct itimerspec *ovalue = (struct itimerspec *)(umword_t)SYSCALL_ARG3(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_posix_timer_t *pt;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_POSIX_TIMER_KOBJ_TYPE)
        return -EINVAL;

    pt = container_of(kobj, mk_posix_timer_t, kobj);

    if (mk_access_ok(VERIFY_READ, value, sizeof(struct itimerspec)))
        return -EFAULT;
    if (ovalue && mk_access_ok(VERIFY_WRITE, ovalue, sizeof(struct itimerspec)))
        return -EFAULT;

    return mk_posix_timer_settime(pt, flags, value, ovalue);
}

/**
 * @brief sys_timer_gettime — 获取定时器剩余时间
 *
 * arg0: handle
 * arg1: struct itimerspec *curr
 */
static long sys_timer_gettime(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    struct itimerspec *curr = (struct itimerspec *)(umword_t)SYSCALL_ARG1(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_posix_timer_t *pt;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_POSIX_TIMER_KOBJ_TYPE)
        return -EINVAL;

    pt = container_of(kobj, mk_posix_timer_t, kobj);

    if (mk_access_ok(VERIFY_WRITE, curr, sizeof(struct itimerspec)))
        return -EFAULT;

    return mk_posix_timer_gettime(pt, curr);
}

/**
 * @brief sys_timer_delete — 删除定时器
 *
 * arg0: handle
 */
static long sys_timer_delete(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_posix_timer_t *pt;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_POSIX_TIMER_KOBJ_TYPE)
        return -EINVAL;

    pt = container_of(kobj, mk_posix_timer_t, kobj);

    /* 释放 handle */
    mk_task_sync_free(task, handle);

    return mk_posix_timer_delete(pt);
}

/**
 * @brief sys_timer_getoverrun — 查询超限计数
 *
 * arg0: handle
 * @return >=0 超限次数，<0 负 errno
 */
static long sys_timer_getoverrun(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_posix_timer_t *pt;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_POSIX_TIMER_KOBJ_TYPE)
        return -EINVAL;

    pt = container_of(kobj, mk_posix_timer_t, kobj);
    return mk_posix_timer_getoverrun(pt);
}

/**
 * @brief sys_timer_wait — 阻塞等待定时器到期
 *
 * arg0: handle
 * arg1: timeout_lo (低 32 位)
 * arg2: timeout_hi (高 32 位)
 * @return 0 成功收到通知，<0 负 errno
 */
static long sys_timer_wait(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG1(entry)
                        | ((uint64_t)SYSCALL_ARG2(entry) << 32);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_posix_timer_t *pt;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_POSIX_TIMER_KOBJ_TYPE)
        return -EINVAL;

    pt = container_of(kobj, mk_posix_timer_t, kobj);
    return mk_posix_timer_wait(pt, timeout_ns);
}

/* ================================================================
 * POSIX 共享内存系统调用
 * ================================================================ */

/**
 * @brief sys_shm_open — 创建或打开命名共享内存
 *
 * arg0: name (用户态字符串指针)
 * arg1: size (若创建，精确分配指定字节数)
 * @return >=0 handle，<0 负 errno
 */
static long sys_shm_open(entry_frame_t *entry)
{
    const char *name = (const char *)(umword_t)SYSCALL_ARG0(entry);
    size_t size = (size_t)SYSCALL_ARG1(entry);

    if (!name)
        return -EINVAL;
    if (mk_access_str_ok(name, MK_SYNC_NAME_MAX_LEN) < 0)
        return -EFAULT;

    return mk_shm_open_by_name(mk_task_get_current(), name, size);
}

/**
 * @brief sys_shm_unlink — 移除共享内存的名称绑定
 *
 * arg0: name (用户态字符串指针)
 * @return 0 成功，<0 负 errno
 */
static long sys_shm_unlink(entry_frame_t *entry)
{
    const char *name = (const char *)(umword_t)SYSCALL_ARG0(entry);

    if (!name)
        return -EINVAL;
    if (mk_access_str_ok(name, MK_SYNC_NAME_MAX_LEN) < 0)
        return -EFAULT;

    return mk_shm_unlink(name);
}

/**
 * @brief sys_shm_getptr — 获取共享内存的数据指针
 *
 * arg0: handle
 * @return 数据指针（umword_t），0 表示错误
 */
static long sys_shm_getptr(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_shm_object_t *shm;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_SHM_KOBJ_TYPE)
        return -EINVAL;

    shm = container_of(kobj, mk_shm_object_t, kobj);
    return (long)(umword_t)mk_shm_getptr(shm);
}

/**
 * @brief sys_shm_getsize — 获取共享内存的实际大小
 *
 * arg0: handle
 * @return 实际大小（字节），<0 负 errno
 */
static long sys_shm_getsize(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_shm_object_t *shm;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_SHM_KOBJ_TYPE)
        return -EINVAL;

    shm = container_of(kobj, mk_shm_object_t, kobj);
    return (long)mk_shm_getsize(shm);
}

/* ================================================================
 * 内核日志系统调用
 * ================================================================ */

#if IS_ENABLED(CONFIG_KLOG) && IS_ENABLED(CONFIG_KLOG_SYSCALL)
static long sys_klog_write(entry_frame_t *entry)
{
    int level = (int)SYSCALL_ARG0(entry);
    const char *tag = (const char *)(umword_t)SYSCALL_ARG1(entry);
    const char *msg = (const char *)(umword_t)SYSCALL_ARG2(entry);

    if (!msg)
        return -EINVAL;
    if (mk_access_str_ok(msg, CONFIG_KLOG_LINE_MAX) < 0)
        return -EFAULT;
    if (tag && mk_access_str_ok(tag, CONFIG_KLOG_LINE_MAX) < 0)
        return -EFAULT;
    if (level < MK_KLOG_ERROR || level > MK_KLOG_VERBOSE)
        return -EINVAL;
    if (!tag)
        tag = "USER";

    mk_klog_write(level, tag, "%s", msg);
    return 0;
}
#else
#define sys_klog_write NULL
#endif

/* ================================================================
 * 条件变量系统调用
 * ================================================================ */

#if IS_ENABLED(CONFIG_CONDVAR)
static long sys_condvar_create(entry_frame_t *entry)
{
    (void)entry;
    mk_task_t *task = mk_task_get_current();
    mk_condvar_t *cv;
    int handle;

    cv = mk_condvar_create();
    if (!cv)
        return -ENOMEM;

    handle = mk_task_sync_alloc(task, &cv->kobj);
    if (handle < 0)
    {
        /* 仅从全局列表移除即释放内存，无需 mk_condvar_destroy：
         * 对象刚创建，无等待者，无需 wakeup + mk_thread_schedule */
        mk_kobject_list_remove(&cv->kobj);
        return handle;
    }

    return handle;
}

static long sys_condvar_wait(entry_frame_t *entry)
{
    int cv_handle = (int)SYSCALL_ARG0(entry);
    int mtx_handle = (int)SYSCALL_ARG1(entry);
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG2(entry)
                        | ((uint64_t)SYSCALL_ARG3(entry) << 32);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj_cv, *kobj_mtx;
    mk_condvar_t *cv;
    mk_mutex_t *mtx;

    kobj_cv = mk_task_sync_get(task, cv_handle);
    if (!kobj_cv || kobj_cv->kobj_type != MK_CONDVAR_KOBJ_TYPE)
        return -EINVAL;

    kobj_mtx = mk_task_sync_get(task, mtx_handle);
    if (!kobj_mtx || kobj_mtx->kobj_type != MK_MUTEX_KOBJ_TYPE)
        return -EINVAL;

    cv = container_of(kobj_cv, mk_condvar_t, kobj);
    mtx = container_of(kobj_mtx, mk_mutex_t, kobj);
    return mk_condvar_wait_timeout_ns(cv, mtx, timeout_ns);
}

static long sys_condvar_signal(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_condvar_t *cv;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_CONDVAR_KOBJ_TYPE)
        return -EINVAL;

    cv = container_of(kobj, mk_condvar_t, kobj);
    return mk_condvar_signal(cv);
}

static long sys_condvar_broadcast(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_condvar_t *cv;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_CONDVAR_KOBJ_TYPE)
        return -EINVAL;

    cv = container_of(kobj, mk_condvar_t, kobj);
    return mk_condvar_broadcast(cv);
}

static long sys_condvar_destroy(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_condvar_t *cv;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_CONDVAR_KOBJ_TYPE)
        return -EINVAL;

    cv = container_of(kobj, mk_condvar_t, kobj);

    /* 先解除名称绑定（若有），防止悬空命名 */
    mk_sync_name_unregister_for_kobj(kobj);

    /* 先从 task 的 handle 表移除，再销毁内核对象 */
    mk_task_sync_free(task, handle);
    mk_condvar_destroy(cv);

    return 0;
}
#else
#define sys_condvar_create    NULL
#define sys_condvar_wait      NULL
#define sys_condvar_signal    NULL
#define sys_condvar_broadcast NULL
#define sys_condvar_destroy   NULL
#endif /* CONFIG_CONDVAR */

/* ================================================================
 * 读写锁系统调用
 * ================================================================ */

#if IS_ENABLED(CONFIG_RWLOCK)
static long sys_rwlock_create(entry_frame_t *entry)
{
    (void)entry;
    mk_task_t *task = mk_task_get_current();
    mk_rwlock_t *rw;
    int handle;

    rw = mk_rwlock_create();
    if (!rw)
        return -ENOMEM;

    handle = mk_task_sync_alloc(task, &rw->kobj);
    if (handle < 0)
    {
        mk_kobject_list_remove(&rw->kobj);
        return handle;
    }

    return handle;
}

static long sys_rwlock_read_lock(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG1(entry)
                        | ((uint64_t)SYSCALL_ARG2(entry) << 32);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_rwlock_t *rw;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_RWLOCK_KOBJ_TYPE)
        return -EINVAL;

    rw = container_of(kobj, mk_rwlock_t, kobj);
    return mk_rwlock_read_lock_timeout_ns(rw, timeout_ns);
}

static long sys_rwlock_read_unlock(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_rwlock_t *rw;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_RWLOCK_KOBJ_TYPE)
        return -EINVAL;

    rw = container_of(kobj, mk_rwlock_t, kobj);
    return mk_rwlock_read_unlock(rw);
}

static long sys_rwlock_write_lock(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    uint64_t timeout_ns = (uint64_t)SYSCALL_ARG1(entry)
                        | ((uint64_t)SYSCALL_ARG2(entry) << 32);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_rwlock_t *rw;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_RWLOCK_KOBJ_TYPE)
        return -EINVAL;

    rw = container_of(kobj, mk_rwlock_t, kobj);
    return mk_rwlock_write_lock_timeout_ns(rw, timeout_ns);
}

static long sys_rwlock_write_unlock(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_rwlock_t *rw;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_RWLOCK_KOBJ_TYPE)
        return -EINVAL;

    rw = container_of(kobj, mk_rwlock_t, kobj);
    return mk_rwlock_write_unlock(rw);
}

static long sys_rwlock_destroy(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_rwlock_t *rw;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_RWLOCK_KOBJ_TYPE)
        return -EINVAL;

    rw = container_of(kobj, mk_rwlock_t, kobj);

    /* 先解除名称绑定（若有） */
    mk_sync_name_unregister_for_kobj(kobj);

    /* 先从 task 的 handle 表移除，再销毁内核对象 */
    mk_task_sync_free(task, handle);
    mk_rwlock_destroy(rw);

    return 0;
}

static long sys_rwlock_get_count(entry_frame_t *entry)
{
    int handle = (int)SYSCALL_ARG0(entry);
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_rwlock_t *rw;
    int readers;
    bool_t writing;

    kobj = mk_task_sync_get(task, handle);
    if (!kobj || kobj->kobj_type != MK_RWLOCK_KOBJ_TYPE)
        return -EINVAL;

    rw = container_of(kobj, mk_rwlock_t, kobj);
    (void)mk_rwlock_get_count(rw, &readers, &writing, NULL);

    /*
     * 返回值打包：低 16 位为 readers 计数，bit 16 为 writing 标志。
     * 负 readers 不应出现，但若出现则截断。
     */
    return (long)((readers & 0xFFFF) | (writing ? (1 << 16) : 0));
}
#else
#define sys_rwlock_create       NULL
#define sys_rwlock_read_lock    NULL
#define sys_rwlock_read_unlock  NULL
#define sys_rwlock_write_lock   NULL
#define sys_rwlock_write_unlock NULL
#define sys_rwlock_destroy      NULL
#define sys_rwlock_get_count    NULL
#endif /* CONFIG_RWLOCK */

/* ================================================================
 * sys_posix_spawn — posix_spawn 系统调用
 *
 * 在当前 task 中加载并启动指定应用，可选文件操作和属性。
 * 返回新进程 PID（正数），失败返回负 errno。
 * ================================================================ */

static long sys_posix_spawn(entry_frame_t *entry)
{
    const char *path             = (const char *)(umword_t)SYSCALL_ARG0(entry);
    char **argv                  = (char **)(umword_t)SYSCALL_ARG1(entry);
    const mk_spawn_factions_t *fa = (const mk_spawn_factions_t *)(umword_t)SYSCALL_ARG2(entry);
    const mk_spawn_attr_t *attr  = (const mk_spawn_attr_t *)(umword_t)SYSCALL_ARG3(entry);

    int argc = 0;
    pid_t pid;
    int ret;

    (void)attr;  /* 嵌入式环境忽略 posix_spawnattr */

    if (!path)
        return -EINVAL;
    if (mk_access_str_ok(path, MK_VFS_MOUNT_PATH_MAX) < 0)
        return -EFAULT;

    if (argv)
    {
        if (mk_access_ok(VERIFY_READ, argv, 33 * sizeof(char *)))
            return -EFAULT;

        for (argc = 0; argv[argc] != NULL; argc++)
        {
            if (argc >= 32)
                return -EINVAL;
            if (mk_access_str_ok((const char *)(umword_t)argv[argc],
                MK_VFS_MOUNT_PATH_MAX) < 0)
                return -EFAULT;
        }
    }

    if (fa && mk_access_ok(VERIFY_READ, fa, sizeof(mk_spawn_factions_t)))
        return -EFAULT;

    ret = mk_app_lunch_ext(path, argc, argv, fa, &pid);
    if (ret < 0)
        return ret;

    return (long)pid;
}

/* ================================================================
 * POSIX 信号系统调用 (CONFIG_SIGNAL)
 * ================================================================ */

#if IS_ENABLED(CONFIG_SIGNAL)

/**
 * @brief kill(pid, sig) — 向进程发送信号
 */
static long sys_kill(entry_frame_t *entry)
{
    int pid = (int)SYSCALL_ARG0(entry);
    int sig = (int)SYSCALL_ARG1(entry);
    mk_task_t *task;
    int took_ref = 0;
    int ret;

    if (sig < 1 || sig >= 32)
        return -EINVAL;

    if (pid == 0 || pid == (int)mk_task_get_current()->pid) {
        /* 发给自身：当前线程持有引用，不额外取 ref */
        task = mk_task_get_current();
    } else {
        task = mk_task_find_by_pid((pid_t)pid);
        took_ref = 1;
    }

    if (!task)
        return -ESRCH;

    ret = signal_send(task, sig);

    if (took_ref)
        mk_kobject_release_dec_and_check(&task->kobj);
    return ret;
}

/**
 * @brief sigaction(sig, act, oact) — 设置/获取信号处理动作
 */
static long sys_sigaction(entry_frame_t *entry)
{
    int sig = (int)SYSCALL_ARG0(entry);
    const struct sigaction *act = (const struct sigaction *)(umword_t)SYSCALL_ARG1(entry);
    struct sigaction *oact = (struct sigaction *)(umword_t)SYSCALL_ARG2(entry);
    mk_task_t *task = mk_task_get_current();
    struct sigaction kern_actmp, oact_tmp;
    int have_oact = 0;

    if (sig < 1 || sig >= 32)
        return -EINVAL;

    /* SIGKILL 的 handler 不可被修改 */
    if (act && sig == SIGKILL)
        return -EINVAL;

    /* 校验并拷贝用户态 act */
    if (act) {
        if (mk_access_ok(VERIFY_READ, act, sizeof(*act)) < 0)
            return -EFAULT;
        kern_actmp = *act;
    }

    /*
     * cpulock 保护 sig_handlers/restorer 的读写原子性，
     * 与 signal_deliver_pending 互斥。
     */
    {
        mword_t s = mk_cpulock_lock();

        if (oact) {
            oact_tmp.sa_handler  = task->sig_handlers[sig];
            oact_tmp.sa_flags    = 0;
            oact_tmp.sa_restorer = task->sig_restorer;
            have_oact = 1;
        }

        if (act) {
            task->sig_handlers[sig] = kern_actmp.sa_handler;
            if (kern_actmp.sa_restorer)
                task->sig_restorer = kern_actmp.sa_restorer;
        }

        mk_cpulock_set(s);
    }

    /* 写 oact 回用户态（锁外） */
    if (have_oact) {
        if (mk_access_ok(VERIFY_WRITE, oact, sizeof(*oact)) < 0)
            return -EFAULT;
        *oact = oact_tmp;
    }

    return 0;
}

/**
 * @brief sigprocmask(how, set, oset) — 操作线程信号屏蔽字
 */
static long sys_sigprocmask(entry_frame_t *entry)
{
    int how = (int)SYSCALL_ARG0(entry);
    uint32_t set = (uint32_t)SYSCALL_ARG1(entry);
    uint32_t *oset = (uint32_t *)(umword_t)SYSCALL_ARG2(entry);
    mk_thread_t *cur = mk_thread_get_current();

    /* 读取旧值 */
    if (oset) {
        if (mk_access_ok(VERIFY_WRITE, oset, sizeof(uint32_t)) < 0)
            return -EFAULT;
        *oset = cur->sig_mask;
    }

    /* 应用新屏蔽字 */
    switch (how) {
    case SIG_BLOCK:
        cur->sig_mask |= set;
        break;
    case SIG_UNBLOCK:
        cur->sig_mask &= ~set;
        break;
    case SIG_SETMASK:
        cur->sig_mask = set;
        break;
    default:
        return -EINVAL;
    }

    /* SIGKILL 始终不可屏蔽 */
    cur->sig_mask &= ~(1UL << SIGKILL);

    return 0;
}

/**
 * @brief sigreturn() — 从信号 handler 返回，恢复中断前的上下文
 */
static long sys_sigreturn(entry_frame_t *entry)
{
    mk_thread_t *cur = mk_thread_get_current();
    uint32_t psp;
    uint32_t *psp_hw;
    long saved_r0;

    if (cur->current_signal < 0)
        return -EINVAL;

    psp = cur->saved_signal_psp;
    psp_hw = (uint32_t *)psp;

    /*
     * 恢复用户 PSP 硬件帧：
     * 将保存的 ef_hard 写回 PSP 栈帧，
     * 供 syscall_ret_user 的 BX LR 硬件弹出。
     */
    psp_hw[0] = cur->saved_signal_ef.ef_hard.rg0[0];  /* r0 */
    psp_hw[1] = cur->saved_signal_ef.ef_hard.rg0[1];  /* r1 */
    psp_hw[2] = cur->saved_signal_ef.ef_hard.rg0[2];  /* r2 */
    psp_hw[3] = cur->saved_signal_ef.ef_hard.rg0[3];  /* r3 */
    psp_hw[4] = cur->saved_signal_ef.ef_hard.r12;
    psp_hw[5] = cur->saved_signal_ef.ef_hard.lr;
    psp_hw[6] = cur->saved_signal_ef.ef_hard.pc;
    psp_hw[7] = cur->saved_signal_ef.ef_hard.xpsr;

    /* 恢复 MSP entry_frame_t：包含 r4-r11 和 ef_hard */
    *entry = cur->saved_signal_ef;
    saved_r0 = (long)cur->saved_signal_ef.ef_hard.rg0[0];

    /* 恢复 PSP */
    arch_set_user_sp(psp);

    /* 清除当前信号屏蔽位，退出 handler 状态 */
    if (cur->current_signal > 0)
        cur->sig_mask &= ~(1UL << cur->current_signal);
    cur->current_signal = -1;

    /* 返回保存的 r0，syscall_entry 会写入 entry->ef_hard.rg0[0] */
    return saved_r0;
}

#endif /* CONFIG_SIGNAL */

/* ================================================================
 * Socket 系统调用 (定义在 src/net/socket/socket_syscalls.c)
 * ================================================================ */
#if IS_ENABLED(CONFIG_NETWORK)
extern long sys_socket(entry_frame_t *entry);
extern long sys_bind(entry_frame_t *entry);
extern long sys_listen(entry_frame_t *entry);
extern long sys_accept(entry_frame_t *entry);
extern long sys_connect(entry_frame_t *entry);
extern long sys_send(entry_frame_t *entry);
extern long sys_recv(entry_frame_t *entry);
extern long sys_sendto(entry_frame_t *entry);
extern long sys_recvfrom(entry_frame_t *entry);
extern long sys_shutdown(entry_frame_t *entry);
extern long sys_getsockopt(entry_frame_t *entry);
extern long sys_setsockopt(entry_frame_t *entry);
extern long sys_getpeername(entry_frame_t *entry);
extern long sys_getsockname(entry_frame_t *entry);
extern long sys_select(entry_frame_t *entry);
#endif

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
#if IS_ENABLED(CONFIG_RTC)
    sys_clock_gettime,       // 40 SYSCALL_CLOCK_GETTIME
    sys_clock_settime,       // 41 SYSCALL_CLOCK_SETTIME
#else
    NULL,                    // 40
    NULL,                    // 41
#endif
    sys_timer_create,        // 42 SYSCALL_TIMER_CREATE
    sys_timer_settime,       // 43 SYSCALL_TIMER_SETTIME
    sys_timer_gettime,       // 44 SYSCALL_TIMER_GETTIME
    sys_timer_delete,        // 45 SYSCALL_TIMER_DELETE
    sys_timer_getoverrun,    // 46 SYSCALL_TIMER_GETOVERRUN
    sys_timer_wait,          // 47 SYSCALL_TIMER_WAIT
    sys_shm_open,            // 48 SYSCALL_SHM_OPEN
    sys_shm_unlink,          // 49 SYSCALL_SHM_UNLINK
    sys_shm_getptr,          // 50 SYSCALL_SHM_GETPTR
    sys_shm_getsize,         // 51 SYSCALL_SHM_GETSIZE
    sys_klog_write,          // 52 SYSCALL_KLOG_WRITE
    sys_condvar_create,      // 53 SYSCALL_CONDVAR_CREATE
    sys_condvar_wait,        // 54 SYSCALL_CONDVAR_WAIT
    sys_condvar_signal,      // 55 SYSCALL_CONDVAR_SIGNAL
    sys_condvar_broadcast,   // 56 SYSCALL_CONDVAR_BROADCAST
    sys_condvar_destroy,     // 57 SYSCALL_CONDVAR_DESTROY
    sys_rwlock_create,       // 58 SYSCALL_RWLOCK_CREATE
    sys_rwlock_read_lock,    // 59 SYSCALL_RWLOCK_READ_LOCK
    sys_rwlock_read_unlock,  // 60 SYSCALL_RWLOCK_READ_UNLOCK
    sys_rwlock_write_lock,   // 61 SYSCALL_RWLOCK_WRITE_LOCK
    sys_rwlock_write_unlock, // 62 SYSCALL_RWLOCK_WRITE_UNLOCK
    sys_rwlock_destroy,      // 63 SYSCALL_RWLOCK_DESTROY
    sys_rwlock_get_count,    // 64 SYSCALL_RWLOCK_GET_COUNT
    sys_thread_join,         // 65 SYSCALL_THREAD_JOIN
    sys_thread_detach,       // 66 SYSCALL_THREAD_DETACH
    sys_thread_self,         // 67 SYSCALL_THREAD_SELF
    sys_tls_set_pthread,     // 68 SYSCALL_TLS_SET_PTHREAD
    sys_tls_get_pthread,     // 69 SYSCALL_TLS_GET_PTHREAD
    sys_thread_cancel,       // 70 SYSCALL_THREAD_CANCEL
    sys_thread_set_prio,     // 71 SYSCALL_THREAD_SET_PRIO
    sys_tls_register_slot,   // 72 SYSCALL_TLS_REGISTER_SLOT
    sys_posix_spawn,         // 73 SYSCALL_POSIX_SPAWN
#if IS_ENABLED(CONFIG_SIGNAL)
    sys_kill,                // 74 SYSCALL_KILL
    sys_sigaction,           // 75 SYSCALL_SIGACTION
    sys_sigprocmask,         // 76 SYSCALL_SIGPROCMASK
    sys_sigreturn,           // 77 SYSCALL_SIGRETURN
#endif
    sys_exit,                // 78 SYSCALL_EXIT
#if IS_ENABLED(CONFIG_NETWORK)
    sys_socket,              // 79 SYSCALL_SOCKET
    sys_bind,                // 80 SYSCALL_BIND
    sys_listen,              // 81 SYSCALL_LISTEN
    sys_accept,              // 82 SYSCALL_ACCEPT
    sys_connect,             // 83 SYSCALL_CONNECT
    sys_send,                // 84 SYSCALL_SEND
    sys_recv,                // 85 SYSCALL_RECV
    sys_sendto,              // 86 SYSCALL_SENDTO
    sys_recvfrom,            // 87 SYSCALL_RECVFROM
    sys_shutdown,            // 88 SYSCALL_SHUTDOWN
    sys_getsockopt,          // 89 SYSCALL_GETSOCKOPT
    sys_setsockopt,          // 90 SYSCALL_SETSOCKOPT
    sys_getpeername,         // 91 SYSCALL_GETPEERNAME
    sys_getsockname,         // 92 SYSCALL_GETSOCKNAME
    sys_select,              // 93 SYSCALL_SELECT
#endif
};

/* ================================================================
 * 系统调用分发
 * ================================================================ */

void syscall_entry(entry_frame_t *entry)
{
    /* syscall number is in r5 */
    umword_t nr = entry->regs[SC_REG5];
    long ret = -ENOSYS;
    mk_thread_t *cur = mk_thread_get_current();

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
        mk_thread_deferred_cb_t cb = cur->deferred_cb;
        cur->deferred_cb = NULL;
        _dmb(ish);
        cb(cur);
    }

    /*
     * 信号递送检查点：
     * 在 deferred_cb 之后执行，确保线程未被终止。
     * 仅在线程不在信号 handler 中时递送（避免嵌套）。
     */
#if IS_ENABLED(CONFIG_SIGNAL)
    if (cur && cur->tk && cur->current_signal < 0) {
        signal_deliver_pending(cur, cur->tk, entry);
    }
#endif

    /* 离开系统调用：允许 PendSV 重定向路径再次生效 */
    if (cur)
        cur->in_syscall = 0;
}