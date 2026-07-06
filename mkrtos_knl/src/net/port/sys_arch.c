/**
 * @file sys_arch.c
 * @brief lwIP OS 抽象层实现 — MKRTOS-Lite 移植
 *
 * 将 lwIP 的 sys_mutex / sys_sem / sys_mbox / sys_thread / sys_now / sys_prot
 * 映射到 MKRTOS-Lite 内核原语。
 *
 * 参考:
 *   lwIP contrib/ports/freertos/sys_arch.c
 *   lwIP doc/sys_arch.txt
 */

#include "lwip/opt.h"
#include "lwip/debug.h"
#include "lwip/def.h"
#include "lwip/sys.h"
#include "lwip/mem.h"
#include "lwip/stats.h"

#include "sys_arch.h"

#include <cpulock.h>
#include <mutex.h>
#include <semaphore.h>
#include <message_queue.h>
#include <thread.h>
#include <timer.h>
#include <arch.h>
#include <err.h>

/* ---- 时间 ---- */

/**
 * @brief 返回当前系统运行毫秒数
 *
 * 使用系统 tick 计数器，假设 CONFIG_SYS_SCHE_HZ = 1000。
 */
u32_t
sys_now(void)
{
    return (u32_t)mk_sys_tick_cnt_get();
}

/**
 * @brief 返回系统 jiffies (tick 计数)
 */
u32_t
sys_jiffies(void)
{
    return (u32_t)mk_sys_tick_cnt_get();
}

/* ---- 临界区保护 (SYS_LIGHTWEIGHT_PROT) ---- */

/**
 * @brief 进入临界区 — 禁用中断/PendSV 调度
 *
 * 单核 Cortex-M3 使用 mk_cpulock_lock() 禁用 PendSV，
 * 而不是完全禁用中断，这样 SysTick 仍能正常工作。
 */
sys_prot_t
sys_arch_protect(void)
{
    return mk_cpulock_lock();
}

/**
 * @brief 退出临界区 — 恢复先前的中断状态
 */
void
sys_arch_unprotect(sys_prot_t pval)
{
    mk_cpulock_set(pval);
}

/* ---- 互斥锁 ---- */

/**
 * @brief 创建互斥锁
 */
err_t
sys_mutex_new(sys_mutex_t *mutex)
{
    LWIP_ASSERT("mutex != NULL", mutex != NULL);

    mutex->mtx = (void *)mk_mutex_create();
    if (mutex->mtx == NULL) {
        SYS_STATS_INC(mutex.err);
        return ERR_MEM;
    }
    SYS_STATS_INC_USED(mutex);
    return ERR_OK;
}

/**
 * @brief 锁定互斥锁（永久等待）
 */
void
sys_mutex_lock(sys_mutex_t *mutex)
{
    int ret;
    LWIP_ASSERT("mutex != NULL", mutex != NULL);
    LWIP_ASSERT("mutex->mtx != NULL", mutex->mtx != NULL);

    ret = mk_mutex_lock((mk_mutex_t *)mutex->mtx);
    LWIP_ASSERT("mutex lock failed", ret == 0);
}

/**
 * @brief 解锁互斥锁
 */
void
sys_mutex_unlock(sys_mutex_t *mutex)
{
    int ret;
    LWIP_ASSERT("mutex != NULL", mutex != NULL);
    LWIP_ASSERT("mutex->mtx != NULL", mutex->mtx != NULL);

    ret = mk_mutex_unlock((mk_mutex_t *)mutex->mtx);
    LWIP_ASSERT("mutex unlock failed", ret == 0);
}

/**
 * @brief 销毁互斥锁
 */
void
sys_mutex_free(sys_mutex_t *mutex)
{
    LWIP_ASSERT("mutex != NULL", mutex != NULL);
    LWIP_ASSERT("mutex->mtx != NULL", mutex->mtx != NULL);

    SYS_STATS_DEC(mutex.used);
    mk_mutex_destroy((mk_mutex_t *)mutex->mtx);
    mutex->mtx = NULL;
}

/* ---- 信号量 ---- */

/**
 * @brief 创建计数信号量
 *
 * @param sem   输出信号量
 * @param count 初始计数
 */
err_t
sys_sem_new(sys_sem_t *sem, u8_t count)
{
    LWIP_ASSERT("sem != NULL", sem != NULL);

    /* 允许任意初始计数，max_count 设为大值 */
    sem->sem = (void *)mk_sem_create((int)count, 65535);
    if (sem->sem == NULL) {
        SYS_STATS_INC(sem.err);
        return ERR_MEM;
    }
    SYS_STATS_INC_USED(sem);
    return ERR_OK;
}

/**
 * @brief 信号量 V 操作（释放）
 */
void
sys_sem_signal(sys_sem_t *sem)
{
    int ret;
    LWIP_ASSERT("sem != NULL", sem != NULL);
    LWIP_ASSERT("sem->sem != NULL", sem->sem != NULL);

    ret = mk_sem_post((mk_semaphore_t *)sem->sem);
    LWIP_ASSERT("sem signal failed", ret == 0);
}

/**
 * @brief 等待信号量（带超时）
 *
 * @param sem        信号量
 * @param timeout_ms 超时时间（毫秒），0 = 永久等待
 * @return 等待时间（非零），或 SYS_ARCH_TIMEOUT（超时）
 */
u32_t
sys_arch_sem_wait(sys_sem_t *sem, u32_t timeout_ms)
{
    int ret;
    umword_t to = (timeout_ms == 0) ? MK_WAIT_FOREVER : (umword_t)timeout_ms;

    LWIP_ASSERT("sem != NULL", sem != NULL);
    LWIP_ASSERT("sem->sem != NULL", sem->sem != NULL);

    ret = mk_sem_wait_timeout((mk_semaphore_t *)sem->sem, to);
    if (ret == -ETIMEDOUT) {
        return SYS_ARCH_TIMEOUT;
    }
    LWIP_ASSERT("sem wait failed", ret == 0);
    return 1; /* 返回非零表示成功获取 */
}

/**
 * @brief 销毁信号量
 */
void
sys_sem_free(sys_sem_t *sem)
{
    LWIP_ASSERT("sem != NULL", sem != NULL);
    LWIP_ASSERT("sem->sem != NULL", sem->sem != NULL);

    SYS_STATS_DEC(sem.used);
    mk_sem_destroy((mk_semaphore_t *)sem->sem);
    sem->sem = NULL;
}

/* ---- 消息邮箱 (Message Queue) ---- */

/**
 * @brief 创建消息邮箱
 *
 * @param mbox 输出邮箱
 * @param size 最大消息数
 */
err_t
sys_mbox_new(sys_mbox_t *mbox, int size)
{
    LWIP_ASSERT("mbox != NULL", mbox != NULL);
    LWIP_ASSERT("size > 0", size > 0);

    mbox->mq = (void *)mk_mq_create((size_t)size, sizeof(void *));
    if (mbox->mq == NULL) {
        SYS_STATS_INC(mbox.err);
        return ERR_MEM;
    }
    SYS_STATS_INC_USED(mbox);
    return ERR_OK;
}

/**
 * @brief 向邮箱发送消息（阻塞直至成功）
 */
void
sys_mbox_post(sys_mbox_t *mbox, void *msg)
{
    int ret;
    LWIP_ASSERT("mbox != NULL", mbox != NULL);
    LWIP_ASSERT("mbox->mq != NULL", mbox->mq != NULL);

    ret = mk_mq_send((mk_message_queue_t *)mbox->mq, &msg);
    LWIP_ASSERT("mbox post failed", ret == 0);
}

/**
 * @brief 尝试向邮箱发送消息（非阻塞）
 */
err_t
sys_mbox_trypost(sys_mbox_t *mbox, void *msg)
{
    int ret;
    LWIP_ASSERT("mbox != NULL", mbox != NULL);
    LWIP_ASSERT("mbox->mq != NULL", mbox->mq != NULL);

    ret = mk_mq_try_send((mk_message_queue_t *)mbox->mq, &msg);
    if (ret == 0) {
        return ERR_OK;
    }
    SYS_STATS_INC(mbox.err);
    return ERR_MEM;
}

/**
 * @brief 从 ISR 上下文向邮箱发送消息
 */
err_t
sys_mbox_trypost_fromisr(sys_mbox_t *mbox, void *msg)
{
    int ret;
    LWIP_ASSERT("mbox != NULL", mbox != NULL);
    LWIP_ASSERT("mbox->mq != NULL", mbox->mq != NULL);

    ret = mk_mq_send_from_isr((mk_message_queue_t *)mbox->mq, &msg);
    if (ret == 0) {
        return ERR_OK;
    }
    SYS_STATS_INC(mbox.err);
    return ERR_MEM;
}

/**
 * @brief 从邮箱获取消息（带超时）
 *
 * @param mbox       邮箱
 * @param msg        输出消息指针
 * @param timeout_ms 超时（毫秒），0 = 永久等待
 * @return 等待时间（非零），或 SYS_ARCH_TIMEOUT（超时）
 */
u32_t
sys_arch_mbox_fetch(sys_mbox_t *mbox, void **msg, u32_t timeout_ms)
{
    ssize_t ret;
    void *buf;
    umword_t to = (timeout_ms == 0) ? MK_WAIT_FOREVER : (umword_t)timeout_ms;

    LWIP_ASSERT("mbox != NULL", mbox != NULL);
    LWIP_ASSERT("mbox->mq != NULL", mbox->mq != NULL);

    ret = mk_mq_recv_timeout((mk_message_queue_t *)mbox->mq, &buf, to);
    if (ret == -ETIMEDOUT) {
        if (msg != NULL) {
            *msg = NULL;
        }
        return SYS_ARCH_TIMEOUT;
    }
    if (msg != NULL) {
        *msg = buf;
    }
    return 1;
}

/**
 * @brief 尝试从邮箱获取消息（非阻塞）
 *
 * @return 0（成功），SYS_MBOX_EMPTY（邮箱为空）
 */
u32_t
sys_arch_mbox_tryfetch(sys_mbox_t *mbox, void **msg)
{
    ssize_t ret;
    void *buf;

    LWIP_ASSERT("mbox != NULL", mbox != NULL);
    LWIP_ASSERT("mbox->mq != NULL", mbox->mq != NULL);

    ret = mk_mq_recv_timeout((mk_message_queue_t *)mbox->mq, &buf, 0);
    if (ret == -ETIMEDOUT) {
        if (msg != NULL) {
            *msg = NULL;
        }
        return SYS_MBOX_EMPTY;
    }
    if (msg != NULL) {
        *msg = buf;
    }
    return 0;
}

/**
 * @brief 销毁邮箱
 */
void
sys_mbox_free(sys_mbox_t *mbox)
{
    LWIP_ASSERT("mbox != NULL", mbox != NULL);
    LWIP_ASSERT("mbox->mq != NULL", mbox->mq != NULL);

    SYS_STATS_DEC(mbox.used);
    mk_mq_destroy((mk_message_queue_t *)mbox->mq);
    mbox->mq = NULL;
}

/* ---- 线程 ---- */

/**
 * @brief 创建新线程
 *
 * @param name      线程名称
 * @param thread    线程入口函数
 * @param arg       线程参数
 * @param stacksize 栈大小（字节）
 * @param prio      lwIP 优先级（值越小优先级越高）
 */
sys_thread_t
sys_thread_new(const char *name, lwip_thread_fn thread, void *arg,
               int stacksize, int prio)
{
    sys_thread_t lwip_thread;
    mk_thread_t *th;

    LWIP_ASSERT("invalid stacksize", stacksize > 0);
    LWIP_UNUSED_ARG(name);

    th = mk_thread_create_run((size_t)stacksize, prio, /* +2 避免与内核关键线程冲突 */
                              (void (*)(void *))thread, arg);
    LWIP_ASSERT("thread create failed", th != NULL);

    lwip_thread.th = (void *)th;
    return lwip_thread;
}

/* ---- 初始化 (由 lwip_init 调用) ---- */

/**
 * @brief OS 抽象层初始化
 *
 * 在 MKRTOS 中无需额外初始化：mutex/sem/mbox 都是动态创建的。
 */
void
sys_init(void)
{
    /* 无需初始化 */
}
