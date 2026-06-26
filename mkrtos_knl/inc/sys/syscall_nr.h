/**
 * @file syscall_nr.h
 * @brief 系统调用号定义 — 内核与用户态共享 (Single Source of Truth)
 *
 * 本文件是 syscall 号的唯一权威来源。
 * - 内核通过 include path 直接引用
 * - 用户态通过构建系统在编译前拷贝到 mkrtos_user/inc/sys/ 下
 */

#pragma once

#define SYSCALL_REBOOT         0
#define SYSCALL_OPEN           1   /* 注意: 旧名为 SYCALL_OPEN (typo)，现已修正 */
#define SYSCALL_CLOSE          2
#define SYSCALL_READ           3
#define SYSCALL_WRITE          4
#define SYSCALL_LSEEK          5
#define SYSCALL_IOCTL          6
#define SYSCALL_STAT           7
#define SYSCALL_FSTAT          8
#define SYSCALL_LSTAT          9
#define SYSCALL_MKDIR         10
#define SYSCALL_RMDIR         11
#define SYSCALL_UNLINK        12
#define SYSCALL_RENAME        13
#define SYSCALL_SLEEP_NS      14
#define SYSCALL_POLL          15
#define SYSCALL_MKFIFO        17
#define SYSCALL_THREAD_CREATE 18
#define SYSCALL_THREAD_EXIT   19
#define SYSCALL_MUTEX_CREATE  20
#define SYSCALL_MUTEX_LOCK    21
#define SYSCALL_MUTEX_TRYLOCK 22
#define SYSCALL_MUTEX_UNLOCK  23
#define SYSCALL_MUTEX_DESTROY 24
#define SYSCALL_SEM_CREATE    25
#define SYSCALL_SEM_WAIT      26
#define SYSCALL_SEM_TRYWIT   27
#define SYSCALL_SEM_POST      28
#define SYSCALL_SEM_DESTROY   29
#define SYSCALL_SEM_GET_COUNT 30
#define SYSCALL_MUTEX_LOCK_NS 31
#define SYSCALL_SEM_WAIT_NS          32
#define SYSCALL_SYNC_CREATE_NAMED    33  /** arg0=type(0=mutex,1=sem,2=mq), arg1=name, arg2=extra1, arg3=extra2 */
#define SYSCALL_SYNC_OPEN_NAMED      34  /** arg0=type, arg1=name */
#define SYSCALL_SYNC_CLOSE           35  /** arg0=handle */
#define SYSCALL_MQ_SEND              36  /** arg0=handle, arg1=data, arg2=timeout_lo, arg3=timeout_hi */
#define SYSCALL_MQ_RECV              37  /** arg0=handle, arg1=buf,  arg2=timeout_lo, arg3=timeout_hi */
#define SYSCALL_MQ_GET_COUNT         38  /** arg0=handle */
#define SYSCALL_SYNC_GET_REFCOUNT    39  /** arg0=handle */
#define SYSCALL_CLOCK_GETTIME        40  /** arg0=clock_id, arg1=struct timespec* */
#define SYSCALL_CLOCK_SETTIME        41  /** arg0=clock_id, arg1=const struct timespec* */
#define SYSCALL_TIMER_CREATE         42  /** arg0=clock_id */
#define SYSCALL_TIMER_SETTIME        43  /** arg0=handle, arg1=flags, arg2=const struct itimerspec*, arg3=struct itimerspec* */
#define SYSCALL_TIMER_GETTIME        44  /** arg0=handle, arg1=struct itimerspec* */
#define SYSCALL_TIMER_DELETE         45  /** arg0=handle */
#define SYSCALL_TIMER_GETOVERRUN     46  /** arg0=handle */
#define SYSCALL_TIMER_WAIT           47  /** arg0=handle, arg1=timeout_lo, arg2=timeout_hi */
#define SYSCALL_SHM_OPEN             48  /** arg0=name, arg1=size */
#define SYSCALL_SHM_UNLINK           49  /** arg0=name */
#define SYSCALL_SHM_GETPTR           50  /** arg0=handle */
#define SYSCALL_SHM_GETSIZE          51  /** arg0=handle */
#define SYSCALL_KLOG_WRITE          52  /** arg0=level, arg1=tag, arg2=msg */
#define SYSCALL_CONDVAR_CREATE      53  /** condvar_create(void) -> handle */
#define SYSCALL_CONDVAR_WAIT        54  /** arg0=cv_handle, arg1=mtx_handle, arg2=timeout_lo, arg3=timeout_hi */
#define SYSCALL_CONDVAR_SIGNAL      55  /** arg0=cv_handle */
#define SYSCALL_CONDVAR_BROADCAST   56  /** arg0=cv_handle */
#define SYSCALL_CONDVAR_DESTROY     57  /** arg0=cv_handle */
#define SYSCALL_RWLOCK_CREATE      58  /** rwlock_create(void) -> handle */
#define SYSCALL_RWLOCK_READ_LOCK   59  /** arg0=handle, arg1/arg2=timeout_ns lo/hi */
#define SYSCALL_RWLOCK_READ_UNLOCK 60  /** arg0=handle */
#define SYSCALL_RWLOCK_WRITE_LOCK  61  /** arg0=handle, arg1/arg2=timeout_ns lo/hi */
#define SYSCALL_RWLOCK_WRITE_UNLOCK 62 /** arg0=handle */
#define SYSCALL_RWLOCK_DESTROY     63  /** arg0=handle */
#define SYSCALL_RWLOCK_GET_COUNT   64  /** arg0=handle */
