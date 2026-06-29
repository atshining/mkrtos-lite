#pragma once

#include <types.h>
#include <kobject.h>
#include <mutex.h>
#include <slist.h>
#include <thread.h>
#include <task_mem.h>
#include <util.h>
#if IS_ENABLED(CONFIG_VFS)
#include <vfs.h>
#endif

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
    mutex_t lock;                                                  //!< 锁
} pid_m_t;

/*
 * Per-task sync handle table size.
 *
 * Default 32 (was 16 before POSIX timer and SHM support were added).
 * Shared by mutex, semaphore, message queue, POSIX timer, and SHM handles.
 * Increase if a single task needs more concurrent sync objects.
 */
#ifndef CONFIG_TASK_SYNC_MAX
#define CONFIG_TASK_SYNC_MAX 32
#endif
#define TASK_SYNC_MAX CONFIG_TASK_SYNC_MAX

typedef struct task
{
    kobject_t kobj;           //!< 内核对象
    slist_head_t thread_list; //!< 线程链表
    slist_head_t dead_node;   //!< dead_task_list 节点（独立于 kobj.node）
    task_mem_t mem;           //!< 内存管理
    pid_t pid;                //!< 进程ID
    umword_t text_addr;       //!< 代码段起始地址（用于 CmBacktrace addr2line）
    size_t text_size;         //!< 代码段大小
    umword_t tls_header_addr; //!< 用户态 TLS header 地址 (= ram_base + data_offset)
#if IS_ENABLED(CONFIG_VFS)
    vfs_fdtable_t fdtable;    //!< 文件描述符表
#endif
    kobject_t *sync_table[TASK_SYNC_MAX];                       //!< handle → kobject 映射
    umword_t sync_bitmap[ROUND_UP(TASK_SYNC_MAX, sizeof(umword_t) * 8)]; //!< handle bitmap
} task_t;

static inline char *task_get_name(task_t *task)
{
    return kobject_get_name(&task->kobj);
}

void task_attach_thread(task_t *task, thread_t *th);

/**
 * @brief 将线程从所属 task 的 thread_list 中移除（需持有 cpulock）
 */
void task_detach_thread(task_t *task, thread_t *th);

/**
 * @brief 若 task 中无剩余线程，释放 task 级资源并标记 dead
 *
 * 必须在 task_detach_thread 之后、cpulock 释放前调用。
 * 释放 usp_ram 和 MPU regions，调用 task_mark_dead。
 */
void task_release_if_last(task_t *task);
static inline char *task_get_current_name(void)
{
    return kobject_get_name(&thread_get_current()->kobj);
}
static inline task_t *task_get_current(void)
{
    return thread_get_current()->tk;
}
int task_init(task_t *task, int is_lock);
task_t *task_create(void);

/* per-task sync object management */
int task_sync_alloc(task_t *task, kobject_t *kobj);
void task_sync_free(task_t *task, int handle);
kobject_t *task_sync_get(task_t *task, int handle);
int sync_close(task_t *task, int handle);
void task_sync_cleanup(task_t *task);

/* dead task 回收（由 idle 线程调用） */
void task_mark_dead(task_t *task);
void task_reap_dead(void);
