
#include <asm/thread_arch.h>
#include <err.h>
#include <util.h>
#include <sys/syscall_nr.h>
#if IS_ENABLED(CONFIG_VFS)
#include <vfs.h>
#endif
#include <mutex.h>
#include <semaphore.h>
#include <task.h>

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
#endif /* CONFIG_VFS */

/* ================================================================
 * 同步对象系统调用实现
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

    if (timeout_ms == 0)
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

    if (timeout_ms == 0)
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
    NULL,         // 14
    NULL,         // 15
    NULL,         // 16
    NULL,              // 17 SYSCALL_MKFIFO
    NULL,              // 18 SYSCALL_THREAD_CREATE
    NULL,              // 19 SYSCALL_THREAD_EXIT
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
    sys_mutex_lock_ns, // 31 SYSCALL_MUTEX_LOCK_NS
    sys_sem_wait_ns,   // 32 SYSCALL_SEM_WAIT_NS
};

/* ================================================================
 * 系统调用分发
 * ================================================================ */

void syscall_entry(entry_frame_t *entry)
{
    /* syscall number is in r5 */
    umword_t nr = entry->regs[SC_REG5];
    long ret = -ENOSYS;

    if (nr < ARRARY_LEN(syscall_table) && syscall_table[nr])
    {
        ret = syscall_table[nr](entry);
    }

    /* 返回值写入 r0 */
    entry->ef_hard.rg0[0] = (umword_t)ret;
}