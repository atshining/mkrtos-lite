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

struct mk_task;
typedef struct mk_task mk_task_t;

#define MK_SYS_PID_MAX 16
/**
 * 进程PID管理结构体
 */
typedef struct mk_pid_m
{
    mk_task_t *tks[MK_SYS_PID_MAX];                                      //!< 进程对象指针数组
    umword_t bit_map[ROUND_UP(MK_SYS_PID_MAX, sizeof(umword_t) * 8)]; //!< 位图，表示pid的使用情况
    mk_mutex_t lock;                                                  //!< 锁
} mk_pid_m_t;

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
#define MK_TASK_SYNC_MAX CONFIG_TASK_SYNC_MAX

typedef struct mk_task
{
    mk_kobject_t kobj;           //!< 内核对象
    mk_slist_head_t thread_list; //!< 线程链表
    mk_slist_head_t dead_node;   //!< dead_task_list 节点（独立于 kobj.node）
    mk_task_mem_t mem;           //!< 内存管理
    pid_t pid;                //!< 进程ID
    umword_t text_addr;       //!< 代码段起始地址（用于 CmBacktrace addr2line）
    size_t text_size;         //!< 代码段大小
    umword_t tls_header_addr; //!< 用户态 TLS header 地址 (= ram_base + data_offset)
#if IS_ENABLED(CONFIG_VFS)
    mk_vfs_fdtable_t fdtable;    //!< 文件描述符表
#endif
    mk_kobject_t *sync_table[MK_TASK_SYNC_MAX];                       //!< handle → kobject 映射
    umword_t sync_bitmap[ROUND_UP(MK_TASK_SYNC_MAX, sizeof(umword_t) * 8)]; //!< handle bitmap
#if IS_ENABLED(CONFIG_SIGNAL)
    uint32_t sig_pending;                     //!< 待处理信号位图 (bit 1-31)
    void (*sig_handlers[32])(int);            //!< 信号处理函数指针数组 (idx 0 unused)
    void (*sig_restorer)(void);               //!< sigreturn 蹦床地址（用户态，所有信号共享）
#endif
} mk_task_t;

static inline char *mk_task_get_name(mk_task_t *task)
{
    return mk_kobject_get_name(&task->kobj);
}

/* PID 管理器早期初始化（幂等，必须在 mk_knl_task_init 之前调用） */
void mk_pid_manager_init(void);

void mk_task_attach_thread(mk_task_t *task, mk_thread_t *th);

/**
 * @brief 将线程从所属 task 的 thread_list 中移除（需持有 cpulock）
 */
void mk_task_detach_thread(mk_task_t *task, mk_thread_t *th);

/**
 * @brief 若 task 中无剩余线程，释放 task 级资源并标记 dead
 *
 * 必须在 mk_task_detach_thread 之后、cpulock 释放前调用。
 * 释放 usp_ram 和 MPU regions，调用 mk_task_mark_dead。
 */
void mk_task_release_if_last(mk_task_t *task);
static inline char *mk_task_get_current_name(void)
{
    return mk_kobject_get_name(&mk_thread_get_current()->kobj);
}
static inline mk_task_t *mk_task_get_current(void)
{
    return mk_thread_get_current()->tk;
}
int mk_task_init(mk_task_t *task, int is_lock);
mk_task_t *mk_task_create(void);

/* per-task sync object management */
int mk_task_sync_alloc(mk_task_t *task, mk_kobject_t *kobj);
void mk_task_sync_free(mk_task_t *task, int handle);
mk_kobject_t *mk_task_sync_get(mk_task_t *task, int handle);
int mk_sync_close(mk_task_t *task, int handle);
void mk_task_sync_cleanup(mk_task_t *task);

/* dead task 回收（由 idle 线程调用） */
void mk_task_mark_dead(mk_task_t *task);
void mk_task_reap_dead(void);

/* Task 查找与终止 */
mk_task_t *mk_task_find_by_pid(pid_t pid);
void mk_task_kill(mk_task_t *task);
