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
#define SYSCALL_SEM_WAIT_NS   32
