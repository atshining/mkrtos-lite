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
#define SYSCALL_CONDVAR_CREATE      53  /** mk_condvar_create(void) -> handle */
#define SYSCALL_CONDVAR_WAIT        54  /** arg0=cv_handle, arg1=mtx_handle, arg2=timeout_lo, arg3=timeout_hi */
#define SYSCALL_CONDVAR_SIGNAL      55  /** arg0=cv_handle */
#define SYSCALL_CONDVAR_BROADCAST   56  /** arg0=cv_handle */
#define SYSCALL_CONDVAR_DESTROY     57  /** arg0=cv_handle */
#define SYSCALL_RWLOCK_CREATE      58  /** mk_rwlock_create(void) -> handle */
#define SYSCALL_RWLOCK_READ_LOCK   59  /** arg0=handle, arg1/arg2=timeout_ns lo/hi */
#define SYSCALL_RWLOCK_READ_UNLOCK 60  /** arg0=handle */
#define SYSCALL_RWLOCK_WRITE_LOCK  61  /** arg0=handle, arg1/arg2=timeout_ns lo/hi */
#define SYSCALL_RWLOCK_WRITE_UNLOCK 62 /** arg0=handle */
#define SYSCALL_RWLOCK_DESTROY     63  /** arg0=handle */
#define SYSCALL_RWLOCK_GET_COUNT   64  /** arg0=handle */

/* ---- pthread 扩展 ---- */
#define SYSCALL_THREAD_JOIN        65  /** arg0=tid, arg1/arg2=timeout_ns (lo/hi) */
#define SYSCALL_THREAD_DETACH      66  /** arg0=tid */
#define SYSCALL_THREAD_SELF        67  /** 无参数, 返回 tid */
#define SYSCALL_TLS_SET_PTHREAD    68  /** arg0=tid(0=self), arg1=pthread_ptr */
#define SYSCALL_TLS_GET_PTHREAD    69  /** arg0=tid(0=self), 返回 pthread_ptr */
#define SYSCALL_THREAD_CANCEL      70  /** arg0=tid, 设置取消标志 + 若阻塞则强制唤醒 */
#define SYSCALL_THREAD_SET_PRIO    71  /** arg0=tid(0=self), arg1=new_prio */
#define SYSCALL_TLS_REGISTER_SLOT  72  /** arg0=用户态 tls_header 变量地址 (task 级) */
#define SYSCALL_POSIX_SPAWN       73  /** arg0=path, arg1=argv, arg2=file_actions, arg3=attr */

/* ---- POSIX 信号 ---- */
#define SYSCALL_KILL              74  /** arg0=pid, arg1=sig */
#define SYSCALL_SIGACTION         75  /** arg0=sig, arg1=act_ptr, arg2=oact_ptr */
#define SYSCALL_SIGPROCMASK       76  /** arg0=how, arg1=set, arg2=oset_ptr */
#define SYSCALL_SIGRETURN         77  /** 恢复信号中断前的上下文 */

/* ---- 网络 Socket ---- */
#define SYSCALL_SOCKET            79  /** arg0=domain, arg1=type, arg2=protocol */
#define SYSCALL_BIND              80  /** arg0=sockfd, arg1=addr, arg2=addrlen */
#define SYSCALL_LISTEN            81  /** arg0=sockfd, arg1=backlog */
#define SYSCALL_ACCEPT            82  /** arg0=sockfd, arg1=addr, arg2=addrlen */
#define SYSCALL_CONNECT           83  /** arg0=sockfd, arg1=addr, arg2=addrlen */
#define SYSCALL_SEND              84  /** arg0=sockfd, arg1=buf, arg2=len, arg3=flags */
#define SYSCALL_RECV              85  /** arg0=sockfd, arg1=buf, arg2=len, arg3=flags */
#define SYSCALL_SENDTO            86  /** arg0=sockfd, arg1=packed_args_ptr */
#define SYSCALL_RECVFROM          87  /** arg0=sockfd, arg1=packed_args_ptr */
#define SYSCALL_SHUTDOWN          88  /** arg0=sockfd, arg1=how */
#define SYSCALL_GETSOCKOPT        89  /** arg0=sockfd, arg1=level, arg2=optname, arg3=optval_ptr */
#define SYSCALL_SETSOCKOPT        90  /** arg0=sockfd, arg1=level, arg2=optname, arg3=optval_ptr */
#define SYSCALL_GETPEERNAME       91  /** arg0=sockfd, arg1=addr, arg2=addrlen */
#define SYSCALL_GETSOCKNAME       92  /** arg0=sockfd, arg1=addr, arg2=addrlen */
#define SYSCALL_SELECT            93  /** arg0=nfds, arg1=readfds, arg2=writefds, arg3=exceptfds+timeout */

/* ---- 进程控制 ---- */
#define SYSCALL_EXIT              78  /** arg0=exit_code, 终止整个 task */
