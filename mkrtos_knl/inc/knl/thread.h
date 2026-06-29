#pragma once

#include <types.h>
#include <scheduler.h>
#include <ref.h>
#include <arch.h>
#include <kobject.h>
#include <asm/thread_arch.h>
#include <timer.h>
#include <semaphore.h>
struct task;
typedef struct task task_t;

#define THREAD_KNL_PRIO 2

typedef struct sched
{
    int prio;
    slist_head_t node;
} sched_t;

static inline void sched_init(sched_t *sche)
{
    slist_init(&sche->node);
    sche->prio = 0;
}

enum thread_state
{
    THREAD_IDLE = 0x0,    //!< 空闲状态
    THREAD_SUSPEND = 0x1, //!< 只有接收和发送ipc消息时才能挂起
    THREAD_READY = 0x2,   //!< 在就绪队列中
    THREAD_DYING = 0x100, //!< 即将退出
    THREAD_DEAD = 0x200,  //!< 已退出

    /* 异常唤醒原因标志（与 THREAD_READY 组合，调度 bit 检查不受影响） */
    THREAD_WAKEUP_SIGNAL = 0x10, //!< 信号唤醒
    THREAD_WAKEUP_FORCE = 0x20,  //!< 强制唤醒
};

#define THREAD_MAGIC 0xdeadead //!< 用于栈溢出检测

typedef struct thread
{
    kobject_t kobj; //!< 线程对象
    sched_t sche;   //!< 调度节点
    sp_info_t sp;   //!< sp信息

    task_t *tk;
    enum thread_state status; //!< 线程状态

    void *k_stack;       //!< 内核栈内存（对齐后）
    size_t k_stack_size; //!< 内核栈大小

    void *usp_bottom; //!< 用户栈低
    size_t usp_size;  //!< 用户栈大小

    slist_head_t del_node; //!< 删除链表节点

    slist_head_t wait_node;                 //!< 同步对象等待链表节点
    int original_prio;                      //!< 优先级继承前的原始优先级
    struct wait_queue *blocking_wq;         //!< 当前阻塞的等待队列 (NULL = 未阻塞)
    timer_t sleep_timer;                    //!< 用于 schedule_timeout 的高精度定时器
    int tid;                                //!< 全局唯一线程ID
    void (*deferred_cb)(struct thread *th); //!< 延迟回调（在安全点触发后自清）
    umword_t in_syscall : 1;                //!< >0 表示线程正在执行系统调用

    /* ---- pthread 支持 ---- */
    void *pthread_ptr;                 //!< 用户态 pthread_internal_t* → 写入 TLS 共享槽
    struct semaphore *join_sem;                  //!< join semaphore ptr (NULL = 未初始化)
    int detachstate : 1;                   //!< 0=JOINABLE, 1=DETACHED
    umword_t cancel_requested : 1;     //!< pthread_cancel 请求标志

    /* ---- CPU 占用率统计 ---- */
    uint64_t runtime_ns;    /* 累计 CPU 运行时间（纳秒） */
    uint64_t last_sched_ns; /* 最近一次被调度切入的时间戳（纳秒） */
    uint32_t sched_count;   /* 调度切入次数 */
    umword_t magic;         /* magic — 8字节对齐：sched_count(4B)+magic(4B)=8B */
} thread_t;

static inline int thread_get_prio(thread_t *th)
{
    return th->sche.prio;
}
static inline void thread_set_prio(thread_t *th, int prio)
{
    th->sche.prio = prio;
}
static inline enum thread_state thread_get_status(thread_t *th)
{
    return th->status;
}
static inline void thread_set_state(thread_t *th,
                                    enum thread_state status)
{
    th->status = status;
    _dmb(ish);
}
static inline void thread_add_state(thread_t *th,
                                    enum thread_state status)
{
    th->status |= status;
    _dmb(ish);
}
static inline void thread_change_state(thread_t *th,
                                       enum thread_state status, enum thread_state mask)
{
    th->status = (th->status & ~mask) | status;
    _dmb(ish);
}

struct mutex;
typedef struct mutex mutex_t;

struct wait_queue;
typedef struct wait_queue wait_queue_t;

thread_t *thread_get_current(void);
thread_t *thread_find_by_tid(int tid);

int thread_init(thread_t *th, int prio, int is_lock);
thread_t *thread_create_without_stack(int prio);
thread_t *thread_create(size_t stack_size, int prio);
void thread_run(thread_t *th);
thread_t *thread_create_run(size_t stack_size, int prio,
                            void (*entry)(void *arg), void *arg);
void thread_schedule(void);
void thread_schedule_defer(void);
void thread_suspend(void);
int thread_change_prio(thread_t *th, int new_prio);
int thread_change_self_prio(int new_prio);

typedef void (*thread_deferred_cb_t)(struct thread *th);

/**
 * @brief 设置线程的延迟回调。
 *
 * 回调在下一个安全点（syscall 退出或 PendSV 返回）以特权 Thread 模式执行。
 * 执行后自动清除。传 NULL 取消已设置的延迟回调。
 */
void thread_deferred_cb_set(thread_t *target, thread_deferred_cb_t cb);

/**
 * @brief 删除任意线程（包括自身）
 *
 * - 目标为自身：设置 deferred_cb 后让出 CPU，下次被调度时在安全点退出。
 * - 目标为其他线程：设置 deferred_cb；若目标阻塞中则强制唤醒。
 */
void thread_delete(thread_t *target);

/**
 * @brief 为尚未分配 TID 的线程分配全局唯一 TID
 *
 * 幂等操作：若已持有有效 TID (>=0) 则直接返回。
 * 用于静态分配的线程（如 knl_thread）在运行时补分配 TID。
 *
 * @return >=0 分配到的 TID，<0 分配失败（TID 池耗尽）
 */
int thread_assign_tid(thread_t *th);

#if IS_ENABLED(CONFIG_THREAD_STAT)
/**
 * @brief 安全遍历所有线程
 *
 * 内部持锁遍历 kobj_list[THREAD_KOBJ_TYPE]。
 * 回调返回 FALSE 可提前终止遍历。
 */
void thread_foreach(bool_t (*cb)(thread_t *, void *), void *arg);

/**
 * @brief 用已知模式填充内核栈（用于最大使用量检测）
 */
void thread_stack_fill(thread_t *th);

/**
 * @brief 获取内核栈最大使用量（字节）
 *
 * 从栈底向上扫描，找到第一个非填充模式的字节，
 * 返回值 = k_stack_size - 首次非零偏移量。
 */
size_t thread_stack_max_usage(thread_t *th);
#endif
