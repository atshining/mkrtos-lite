#pragma once

#include <types.h>
#include <scheduler.h>
#include <ref.h>
#include <arch.h>
#include <kobject.h>
#include <asm/thread_arch.h>

struct task;
typedef struct task task_t;

enum thread_state
{
    THREAD_IDLE = 0x0,    //!< 空闲状态
    THREAD_SUSPEND = 0x2, //!< 只有接收和发送ipc消息时才能挂起
    THREAD_READY = 0x4,   //!< 在就绪队列中
};

#define THREAD_MAGIC 0xdeadead //!< 用于栈溢出检测

typedef struct thread
{
    kobject_t kobj; //!< 线程对象
    sched_t sche;   //!< 调度节点
    sp_info_t sp;   //!< sp信息

    task_t *tk;
    enum thread_state status; //!< 线程状态

    void *usp_bottom; //!< 用户栈低
    size_t usp_size;  //!< 用户栈大小

    umword_t magic; //!< maigc
} thread_t;

static inline int thread_get_prio(thread_t *th)
{
    return th->sche.prio;
}

static inline enum thread_state thread_get_status(thread_t *th)
{
    return th->status;
}
static inline void thread_set_state(thread_t *th, enum thread_state status)
{
    th->status = status;
    _dmb(ish);
}
thread_t *thread_get_current(void);
