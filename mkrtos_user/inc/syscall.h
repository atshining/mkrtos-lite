/**
 * @file syscall.h
 * @brief 用户态系统调用核心 — syscall 号定义与 SVC 调用原语
 *
 * 通过 SVC #128 触发内核系统调用。参数约定：
 *   r5 = syscall 号
 *   r0 = 参数 1 (同时作为返回值)
 *   r1 = 参数 2
 *   r2 = 参数 3
 *   r3 = 参数 4 (目前未使用)
 *
 * 返回值约定：
 *   负数 → 错误码 (errno = -ret)
 *   非负 → 成功返回值
 */

#pragma once

/* ================================================================
 * 系统调用号 — 来自内核共享头文件，构建时自动拷贝
 * ================================================================ */

#include <sys/syscall_nr.h>

/* POSIX 风格别名 */
#define SYS_open    SYSCALL_OPEN
#define SYS_close   SYSCALL_CLOSE
#define SYS_read    SYSCALL_READ
#define SYS_write   SYSCALL_WRITE
#define SYS_lseek   SYSCALL_LSEEK
#define SYS_ioctl   SYSCALL_IOCTL
#define SYS_stat    SYSCALL_STAT
#define SYS_fstat   SYSCALL_FSTAT
#define SYS_lstat   SYSCALL_LSTAT
#define SYS_mkdir   SYSCALL_MKDIR
#define SYS_rmdir   SYSCALL_RMDIR
#define SYS_unlink  SYSCALL_UNLINK
#define SYS_rename  SYSCALL_RENAME
#define SYS_mutex_create  SYSCALL_MUTEX_CREATE
#define SYS_mutex_lock    SYSCALL_MUTEX_LOCK
#define SYS_mutex_trylock SYSCALL_MUTEX_TRYLOCK
#define SYS_mutex_unlock  SYSCALL_MUTEX_UNLOCK
#define SYS_mutex_destroy SYSCALL_MUTEX_DESTROY
#define SYS_sem_create    SYSCALL_SEM_CREATE
#define SYS_sem_wait      SYSCALL_SEM_WAIT
#define SYS_sem_trywait   SYSCALL_SEM_TRYWIT
#define SYS_sem_post      SYSCALL_SEM_POST
#define SYS_sem_destroy   SYSCALL_SEM_DESTROY
#define SYS_sem_get_count SYSCALL_SEM_GET_COUNT
#define SYS_mutex_lock_ns SYSCALL_MUTEX_LOCK_NS
#define SYS_sem_wait_ns   SYSCALL_SEM_WAIT_NS
#define SYS_sleep_ns      SYSCALL_SLEEP_NS
#define SYS_poll          SYSCALL_POLL
#define SYS_thread_create      SYSCALL_THREAD_CREATE
#define SYS_thread_exit        SYSCALL_THREAD_EXIT
#define SYS_sync_create_named  SYSCALL_SYNC_CREATE_NAMED
#define SYS_sync_open_named    SYSCALL_SYNC_OPEN_NAMED
#define SYS_sync_close         SYSCALL_SYNC_CLOSE
#define SYS_mq_send            SYSCALL_MQ_SEND
#define SYS_mq_recv            SYSCALL_MQ_RECV
#define SYS_mq_get_count       SYSCALL_MQ_GET_COUNT
#define SYS_sync_get_refcount  SYSCALL_SYNC_GET_REFCOUNT
#define SYS_clock_gettime      SYSCALL_CLOCK_GETTIME
#define SYS_clock_settime      SYSCALL_CLOCK_SETTIME
#define SYS_timer_create       SYSCALL_TIMER_CREATE
#define SYS_timer_settime      SYSCALL_TIMER_SETTIME
#define SYS_timer_gettime      SYSCALL_TIMER_GETTIME
#define SYS_timer_delete       SYSCALL_TIMER_DELETE
#define SYS_timer_getoverrun   SYSCALL_TIMER_GETOVERRUN
#define SYS_timer_wait         SYSCALL_TIMER_WAIT
#define SYS_shm_open           SYSCALL_SHM_OPEN
#define SYS_shm_unlink         SYSCALL_SHM_UNLINK
#define SYS_shm_getptr         SYSCALL_SHM_GETPTR
#define SYS_shm_getsize        SYSCALL_SHM_GETSIZE
#define SYS_klog_write         SYSCALL_KLOG_WRITE
#define SYS_condvar_create     SYSCALL_CONDVAR_CREATE
#define SYS_condvar_wait       SYSCALL_CONDVAR_WAIT
#define SYS_condvar_signal     SYSCALL_CONDVAR_SIGNAL
#define SYS_condvar_broadcast  SYSCALL_CONDVAR_BROADCAST
#define SYS_condvar_destroy    SYSCALL_CONDVAR_DESTROY
#define SYS_rwlock_create      SYSCALL_RWLOCK_CREATE
#define SYS_rwlock_read_lock   SYSCALL_RWLOCK_READ_LOCK
#define SYS_rwlock_read_unlock SYSCALL_RWLOCK_READ_UNLOCK
#define SYS_rwlock_write_lock  SYSCALL_RWLOCK_WRITE_LOCK
#define SYS_rwlock_write_unlock SYSCALL_RWLOCK_WRITE_UNLOCK
#define SYS_rwlock_destroy     SYSCALL_RWLOCK_DESTROY
#define SYS_rwlock_get_count   SYSCALL_RWLOCK_GET_COUNT
#define SYS_thread_join        SYSCALL_THREAD_JOIN
#define SYS_thread_detach      SYSCALL_THREAD_DETACH
#define SYS_thread_self        SYSCALL_THREAD_SELF
#define SYS_tls_set_pthread    SYSCALL_TLS_SET_PTHREAD
#define SYS_tls_get_pthread    SYSCALL_TLS_GET_PTHREAD
#define SYS_thread_cancel      SYSCALL_THREAD_CANCEL
#define SYS_thread_set_prio    SYSCALL_THREAD_SET_PRIO
#define SYS_tls_register_slot  SYSCALL_TLS_REGISTER_SLOT
#define SYS_posix_spawn        SYSCALL_POSIX_SPAWN
#define SYS_kill               SYSCALL_KILL
#define SYS_sigaction          SYSCALL_SIGACTION
#define SYS_sigprocmask        SYSCALL_SIGPROCMASK
#define SYS_sigreturn          SYSCALL_SIGRETURN
#define SYS_exit               SYSCALL_EXIT

/* ================================================================
 * __syscall — 系统调用原语 (内联汇编)
 *
 * 将 C 调用约定转换为内核期望的寄存器布局后触发 SVC #128。
 * 使用 GCC 寄存器变量确保参数精确放入对应寄存器。
 * ================================================================ */

static inline long __syscall(long nr, long a1, long a2, long a3)
{
    register long _nr asm("r5") = nr;
    register long _r0 asm("r0") = a1;
    register long _r1 asm("r1") = a2;
    register long _r2 asm("r2") = a3;

    asm volatile(
        "svc #128\n"
        : "+r"(_r0)          /* r0 既是输入也是返回值 */
        : "r"(_r1), "r"(_r2), "r"(_nr)
        : "memory", "r3"     /* 内核可能修改内存和 r3 */
    );

    return _r0;
}

/**
 * @brief 4 参数系统调用原语 (额外传递 r3)
 *
 * 与 __syscall 相同，但支持通过 r3 传递第 4 个参数。
 * 当前仅 thread_create 使用。
 */
static inline long __syscall4(long nr, long a1, long a2, long a3, long a4)
{
    register long _nr asm("r5") = nr;
    register long _r0 asm("r0") = a1;
    register long _r1 asm("r1") = a2;
    register long _r2 asm("r2") = a3;
    register long _r3 asm("r3") = a4;

    asm volatile(
        "svc #128\n"
        : "+r"(_r0)
        : "r"(_r1), "r"(_r2), "r"(_r3), "r"(_nr)
        : "memory"
    );

    return _r0;
}
