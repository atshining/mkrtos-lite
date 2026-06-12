#pragma once

#include <types.h>
#include <kobject.h>
#include <slist.h>
#include <thread.h>
#include <task_mem.h>

struct task;
typedef struct task task_t;

#define SYS_PID_MAX 16
/**
 * 进程PID管理结构体
 */
typedef struct pid_m
{
    task_t *tks[SYS_PID_MAX];                                      //!< 进程对象指针数组
    umword_t bit_map[ROUND_UP(SYS_PID_MAX, sizeof(umword_t) * 8)]; //!< 位图，表示pid的使用情况
    spinlock_t lock;                                               //!< 锁
} pid_m_t;

typedef struct task
{
    kobject_t kobj;           //!< 线程对象
    slist_head_t thread_list; //!< 链表节点
    task_mem_t mem;           //!< 内存管理
    pid_t pid;                //!< 进程ID
} task_t;

void task_attach_thread(task_t *task, thread_t *th);