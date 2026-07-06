/**
 * @file sys_arch.h
 * @brief lwIP OS 抽象层类型定义 — MKRTOS-Lite
 *
 * 将 lwIP 的 sys_mutex_t / sys_sem_t / sys_mbox_t / sys_thread_t
 * 映射到 MKRTOS 的原生同步对象。
 *
 * 参考: lwIP contrib/ports/freertos/include/arch/sys_arch.h
 */

#pragma once

#include "lwip/opt.h"
#include "lwip/arch.h"

#include <types.h>

/* ---- 临界区保护 (SYS_LIGHTWEIGHT_PROT) ---- */
typedef u32_t sys_prot_t;

sys_prot_t sys_arch_protect(void);
void sys_arch_unprotect(sys_prot_t pval);

/* ---- 互斥锁 ---- */
struct _sys_mut {
    void *mtx;  /* mk_mutex_t * */
};
typedef struct _sys_mut sys_mutex_t;

#define sys_mutex_valid_val(mutex)   ((mutex).mtx != NULL)
#define sys_mutex_valid(mutex)       (((mutex) != NULL) && sys_mutex_valid_val(*(mutex)))
#define sys_mutex_set_invalid(mutex) ((mutex)->mtx = NULL)

/* ---- 信号量 ---- */
struct _sys_sem {
    void *sem;  /* mk_semaphore_t * */
};
typedef struct _sys_sem sys_sem_t;

#define sys_sem_valid_val(sema)   ((sema).sem != NULL)
#define sys_sem_valid(sema)       (((sema) != NULL) && sys_sem_valid_val(*(sema)))
#define sys_sem_set_invalid(sema) ((sema)->sem = NULL)

/* ---- 消息邮箱 ---- */
struct _sys_mbox {
    void *mq;   /* mk_message_queue_t * */
};
typedef struct _sys_mbox sys_mbox_t;

#define sys_mbox_valid_val(mbox)   ((mbox).mq != NULL)
#define sys_mbox_valid(mbox)       (((mbox) != NULL) && sys_mbox_valid_val(*(mbox)))
#define sys_mbox_set_invalid(mbox) ((mbox)->mq = NULL)

/* ---- 线程 ---- */
struct _sys_thread {
    void *th;   /* mk_thread_t * */
};
typedef struct _sys_thread sys_thread_t;

/* ---- ISR 上下文 (当前在 QEMU 环境 ISR 中可安全调用) ---- */
#define LWIP_NO_SIGNAL      1
