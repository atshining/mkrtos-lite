#pragma once

#include <types.h>
#include <scheduler.h>
#include <ref.h>
#include <arch.h>
#include <kobject.h>
#include <asm/thread_arch.h>
#include <timer.h>
#include <semaphore.h>
struct mk_task;
typedef struct mk_task mk_task_t;

#define MK_THREAD_KNL_PRIO 2

typedef struct mk_sched
{
    int prio;
    mk_slist_head_t node;
} mk_sched_t;

static inline void mk_sched_init(mk_sched_t *sche)
{
    mk_slist_init(&sche->node);
    sche->prio = 0;
}

enum mk_thread_state
{
    MK_THREAD_IDLE = 0x0,    //!< 空闲状态
    MK_THREAD_SUSPEND = 0x1, //!< 只有接收和发送ipc消息时才能挂起
    MK_THREAD_READY = 0x2,   //!< 在就绪队列中
    MK_THREAD_DYING = 0x100, //!< 即将退出
    MK_THREAD_DEAD = 0x200,  //!< 已退出

    /* 异常唤醒原因标志（与 MK_THREAD_READY 组合，调度 bit 检查不受影响） */
    MK_THREAD_WAKEUP_SIGNAL = 0x10, //!< 信号唤醒
    MK_THREAD_WAKEUP_FORCE = 0x20,  //!< 强制唤醒
};

#define MK_THREAD_MAGIC 0xdeadead //!< 用于栈溢出检测

typedef struct mk_thread
{
    mk_kobject_t kobj; //!< 线程对象
    mk_slist_head_t task_node; //!< 线程链表节点，用于链入 task->thread_list
    mk_sched_t sche;   //!< 调度节点
    sp_info_t sp;   //!< sp信息

    mk_task_t *tk;
    enum mk_thread_state status; //!< 线程状态

    void *k_stack;       //!< 内核栈内存（对齐后）
    size_t k_stack_size; //!< 内核栈大小

    /*
     * usp_bottom / usp_size: 用户 RAM 块边界。
     *
     * - 主线程 (mk_app_lunch 创建): 指向 task 拥有的整个用户 RAM 块
     *   (data+bss+heap+stack), 用于 sys_thread_exit 中判断"是否为主线程"
     *   (usp_bottom != NULL 即为主线程)。
     * - spawn 线程 (sys_thread_create 创建): 均为 NULL/0。
     *
     * CmBacktrace 栈溢出检测请使用 usp_stack_low / usp_stack_size。
     */
    void *usp_bottom; //!< 用户 RAM 块低地址 (NULL = 非主线程)
    size_t usp_size;  //!< 用户 RAM 块大小

    /*
     * usp_stack_low / usp_stack_size: 用户栈子区域边界（紧确值）。
     *
     * 仅主线程有效（非 NULL），精确指向 RAM 块内的栈区域。
     * CmBacktrace 使用这两个字段精确检测 PSP 栈溢出，
     * 而非将整个 data+bss+heap+stack 当作"栈"。
     */
    void *usp_stack_low;  //!< 用户栈低地址（栈区域起始）
    size_t usp_stack_size; //!< 用户栈大小

    mk_slist_head_t del_node; //!< 删除链表节点

    mk_slist_head_t wait_node;                 //!< 同步对象等待链表节点
    int original_prio;                      //!< 优先级继承前的原始优先级
    struct mk_wait_queue *blocking_wq;         //!< 当前阻塞的等待队列 (NULL = 未阻塞)
    mk_timer_t sleep_timer;                    //!< 用于 mk_schedule_timeout 的高精度定时器
    int tid;                                //!< 全局唯一线程ID
    void (*deferred_cb)(struct mk_thread *th); //!< 延迟回调（在安全点触发后自清）
    umword_t in_syscall : 1;                //!< >0 表示线程正在执行系统调用

    /* ---- pthread 支持 ---- */
    void *pthread_ptr;                 //!< 用户态 pthread_internal_t* → 写入 TLS 共享槽
    struct mk_semaphore *join_sem;                  //!< join semaphore ptr (NULL = 未初始化)
    int detachstate : 1;                   //!< 0=JOINABLE, 1=DETACHED
    umword_t cancel_requested : 1;     //!< pthread_cancel 请求标志

    /* ---- CPU 占用率统计 ---- */
    uint64_t runtime_ns;    /* 累计 CPU 运行时间（纳秒） */
    uint64_t last_sched_ns; /* 最近一次被调度切入的时间戳（纳秒） */
    uint32_t sched_count;   /* 调度切入次数 */
    
    #if IS_ENABLED(CONFIG_SIGNAL)
    uint32_t sig_mask;              //!< 每线程信号屏蔽字
    uint32_t saved_signal_psp;      //!< 信号中断时的 PSP 值
    entry_frame_t saved_signal_ef;  //!< 保存的完整上下文 (r4-r11 + ef_hard)
    int current_signal;             //!< 当前正在处理的信号号 (-1 = 无)
    #endif

    umword_t magic;         /* magic — 8字节对齐：sched_count(4B)+magic(4B)=8B */
} mk_thread_t;

static inline int mk_thread_get_prio(mk_thread_t *th)
{
    return th->sche.prio;
}
static inline void mk_thread_set_prio(mk_thread_t *th, int prio)
{
    th->sche.prio = prio;
}
static inline enum mk_thread_state mk_thread_get_status(mk_thread_t *th)
{
    return th->status;
}
static inline void mk_thread_set_state(mk_thread_t *th,
                                    enum mk_thread_state status)
{
    th->status = status;
    _dmb(ish);
}
static inline void mk_thread_add_state(mk_thread_t *th,
                                    enum mk_thread_state status)
{
    th->status |= status;
    _dmb(ish);
}
static inline void mk_thread_change_state(mk_thread_t *th,
                                       enum mk_thread_state status, enum mk_thread_state mask)
{
    th->status = (th->status & ~mask) | status;
    _dmb(ish);
}

struct mk_mutex;
typedef struct mk_mutex mk_mutex_t;

struct mk_wait_queue;
typedef struct mk_wait_queue mk_wait_queue_t;

mk_thread_t *mk_thread_get_current(void);
mk_thread_t *mk_thread_find_by_tid(int tid);

int mk_thread_init(mk_thread_t *th, int prio, int is_lock);
mk_thread_t *mk_thread_create_without_stack(int prio);
mk_thread_t *mk_thread_create(size_t stack_size, int prio);
void mk_thread_run(mk_thread_t *th);
mk_thread_t *mk_thread_create_run(size_t stack_size, int prio,
                            void (*entry)(void *arg), void *arg);
void mk_thread_schedule(void);
void mk_thread_schedule_defer(void);
void mk_thread_suspend(void);
int mk_thread_change_prio(mk_thread_t *th, int new_prio);
int mk_thread_change_self_prio(int new_prio);

typedef void (*mk_thread_deferred_cb_t)(struct mk_thread *th);

/**
 * @brief 设置线程的延迟回调。
 *
 * 回调在下一个安全点（syscall 退出或 PendSV 返回）以特权 Thread 模式执行。
 * 执行后自动清除。传 NULL 取消已设置的延迟回调。
 */
void mk_thread_deferred_cb_set(mk_thread_t *target, mk_thread_deferred_cb_t cb);

/**
 * @brief 删除任意线程（包括自身）
 *
 * - 目标为自身：设置 deferred_cb 后让出 CPU，下次被调度时在安全点退出。
 * - 目标为其他线程：设置 deferred_cb；若目标阻塞中则强制唤醒。
 */
void mk_thread_delete(mk_thread_t *target);

/**
 * @brief 为尚未分配 TID 的线程分配全局唯一 TID
 *
 * 幂等操作：若已持有有效 TID (>=0) 则直接返回。
 * 用于静态分配的线程（如 knl_thread）在运行时补分配 TID。
 *
 * @return >=0 分配到的 TID，<0 分配失败（TID 池耗尽）
 */
int mk_thread_assign_tid(mk_thread_t *th);

/**
 * @brief 释放线程 TID，归还到全局 TID 池
 *
 * 线程通过 thread_exit_arch → thread_release 正常退出时由
 * thread_release 自动释放。仅在线程创建失败等异常路径中
 * 需显式调用（线程尚未运行，不会走 thread_release）。
 *
 * 幂等操作：多次释放同一 TID 或释放无效 TID 均为安全空操作。
 *
 * @param tid  线程 ID（>=0 有效）
 */
void thread_id_free(int tid);

#if IS_ENABLED(CONFIG_THREAD_STAT)
/**
 * @brief 安全遍历所有线程
 *
 * 内部持锁遍历 kobj_list[MK_THREAD_KOBJ_TYPE]。
 * 回调返回 FALSE 可提前终止遍历。
 */
void mk_thread_foreach(bool_t (*cb)(mk_thread_t *, void *), void *arg);

/**
 * @brief 用已知模式填充内核栈（用于最大使用量检测）
 */
void mk_thread_stack_fill(mk_thread_t *th);

/**
 * @brief 获取内核栈最大使用量（字节）
 *
 * 从栈底向上扫描，找到第一个非填充模式的字节，
 * 返回值 = k_stack_size - 首次非零偏移量。
 */
size_t mk_thread_stack_max_usage(mk_thread_t *th);
#endif
