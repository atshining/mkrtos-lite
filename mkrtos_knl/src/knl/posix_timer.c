/**
 * @file posix_timer.c
 * @author ATShining (1358745329@qq.com)
 * @brief POSIX 定时器内核实现 — 基于 mk_timer_t 的用户态定时器接口
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 实现 POSIX 兼容的 timer_create/settime/gettime/delete/getoverrun/wait。
 * 通过内联信号量机制替代 POSIX 信号通知。
 */

#include <posix_timer.h>
#include <cpulock.h>
#include <kmem.h>
#include <thread.h>
#include <scheduler.h>
#include <arch.h>
#include <err.h>
#include <time.h>
#include <wait.h>
#include <stdint.h>
#if IS_ENABLED(CONFIG_RTC)
#include <rtc.h>
#endif

/* ================================================================
 * 内部辅助
 * ================================================================ */

/** 将 {tv_sec, tv_nsec} 转换为纳秒，检查溢出 */
static inline int timespec_to_ns(long sec, long nsec, uint64_t *out_ns)
{
    if (sec < 0 || nsec < 0 || nsec >= 1000000000L)
        return -EINVAL;

    /* 安全检查: sec * 1e9 不能溢出 uint64_t (~584 年) */
    uint64_t s = (uint64_t)sec;
    uint64_t ns = (uint64_t)nsec;
    uint64_t total;

    /* 检查乘法溢出 */
    if (s > (UINT64_MAX / 1000000000ULL))
        return -EOVERFLOW;

    total = s * 1000000000ULL + ns;
    *out_ns = total;
    return 0;
}

/* ================================================================
 * ISR 回调
 * ================================================================ */

/**
 * @brief 内核定时器到期回调（在 SysTick ISR 上下文中执行）
 *
 * 递增 overrun 计数，通过内联信号量唤醒等待线程。
 * 对于周期定时器，重新武装下一次到期（one-shot 模式），
 * 从而实现 it_value ≠ it_interval 的正确 POSIX 语义。
 * 使用 mk_thread_schedule_defer() 请求 PendSV 延迟调度。
 */
static bool_t posix_timer_callback(mk_timer_t *ktimer, void *arg)
{
    mk_posix_timer_t *pt = container_of(ktimer, mk_posix_timer_t, timer);
    mword_t status;
    bool_t need_resched = FALSE;
    uint64_t interval_ns;

    (void)arg;

    status = mk_cpulock_lock();

    /* 递增 overrun 计数 */
    pt->overrun++;

    /* 内联信号量 post: 递增计数 */
    pt->sem_count++;

    /* 若有等待者，唤醒最高优先级者 */
    if (!mk_slist_is_empty(&pt->wait_list))
    {
        mk_wait_wake_highest_prio(&pt->wait_list, &need_resched);
    }

    /* 保存周期值（cpulock 内读取，保证一致性） */
    interval_ns = pt->interval_ns;

    mk_cpulock_set(status);

    /* ISR 上下文: 通过 PendSV 延迟上下文切换 */
    if (need_resched)
    {
        mk_thread_schedule_defer();
    }

    /*
     * 周期定时器: 重新武装下一次到期。
     *
     * 在 cpulock 外部调用 mk_timer_start 是安全的:
     * - mk_timer_start 内部自行持有 cpulock
     * - 从 mk_timer_process_expired 的回调中调用 mk_timer_start 是已支持的模式
     *   (mk_timer_process_expired 在回调后检查 tmr->state != MK_TIMER_FIRED
     *    时跳过自己的重装逻辑，由本回调接管)
     * - 首次到期使用 it_value (由 timer_settime 设置)，
     *   后续到期使用 it_interval (由此处重装)
     */
    if (interval_ns > 0)
    {
        mk_timer_start(&pt->timer, interval_ns);
    }

    return need_resched;
}

/* ================================================================
 * 生命周期管理
 * ================================================================ */

/**
 * @brief kobject release 回调 — 释放 mk_posix_timer_t 内存
 */
static bool_t posix_timer_release(mk_kobject_t *kobj)
{
    mk_posix_timer_t *pt = container_of(kobj, mk_posix_timer_t, kobj);
    mk_kmem_free(pt);
    return FALSE;
}

/**
 * @brief 创建 POSIX 定时器
 */
mk_posix_timer_t *mk_posix_timer_create(int clock_id)
{
    mk_posix_timer_t *pt;

    /* 校验 clock_id */
    if (clock_id != CLOCK_MONOTONIC && clock_id != CLOCK_REALTIME)
        return NULL;

#if !IS_ENABLED(CONFIG_RTC)
    if (clock_id == CLOCK_REALTIME)
        return NULL;
#endif

    pt = mk_kmem_alloc_named(sizeof(mk_posix_timer_t), "ptmr");
    if (!pt)
        return NULL;

    /* 初始化 kobject */
    mk_kobject_init(&pt->kobj, MK_POSIX_TIMER_KOBJ_TYPE);
    pt->kobj.release = posix_timer_release;
    mk_kobject_set_name(&pt->kobj, "ptmr");

    /* 初始化内核定时器 */
    mk_timer_init(&pt->timer, posix_timer_callback, NULL);

    /* 初始化字段 */
    pt->clock_id = clock_id;
    pt->overrun = 0;
    pt->flags = 0;
    pt->interval_ns = 0;
    pt->value_ns = 0;
    pt->sem_count = 0;
    mk_slist_init(&pt->wait_list);

    /* 注册到全局 kobject 列表 */
    mk_kobject_list_add(&pt->kobj);

    return pt;
}

/* ================================================================
 * timer_settime
 * ================================================================ */

/**
 * @brief 设置/武装定时器
 */
int mk_posix_timer_settime(mk_posix_timer_t *pt, int flags,
                         const struct itimerspec *value,
                         struct itimerspec *ovalue)
{
    uint64_t value_ns = 0;
    uint64_t interval_ns = 0;
    uint64_t now_ns;
    mword_t status;
    int ret;
    int is_disarm;

    if (!value)
        return -EFAULT;

    if (flags != 0 && flags != MK_TIMER_ABSTIME)
        return -EINVAL;

    /* 读取 value->it_value */
    long val_sec  = value->it_value_tv_sec;
    long val_nsec = value->it_value_tv_nsec;
    /* 读取 value->it_interval */
    long int_sec  = value->it_interval_tv_sec;
    long int_nsec = value->it_interval_tv_nsec;

    /* 校验时间值 */
    if (val_nsec < 0 || val_nsec >= 1000000000L)
        return -EINVAL;
    if (int_nsec < 0 || int_nsec >= 1000000000L)
        return -EINVAL;

    is_disarm = (val_sec == 0 && val_nsec == 0);

    /*
     * ============================================================
     * 阶段 1: 所有重计算在 cpulock 外部完成
     *
     * 包括:
     * - ovalue 快照（非原子快照可接受，POSIX 本身不保证原子性）
     * - 时间值校验和转换（纯算术，无共享状态访问）
     * - RTC 硬件读取（可能耗时数毫秒）
     * - rtc_to_epoch 日历运算（数百周期）
     * - MK_TIMER_ABSTIME 绝对时间 → 相对偏移转换
     * ============================================================
     */

    /* 1a. 预计算 ovalue（非原子快照） */
    if (ovalue)
    {
        if (mk_timer_is_active(&pt->timer))
        {
            uint64_t now = mk_time_now_ns();
            uint64_t rem_ns = 0;
            if (pt->timer.expiry_ns > now)
                rem_ns = pt->timer.expiry_ns - now;

            ovalue->it_value_tv_sec  = (long)(rem_ns / 1000000000ULL);
            ovalue->it_value_tv_nsec = (long)(rem_ns % 1000000000ULL);
        }
        else
        {
            ovalue->it_value_tv_sec  = 0;
            ovalue->it_value_tv_nsec = 0;
        }
        ovalue->it_interval_tv_sec  = (long)(pt->interval_ns / 1000000000ULL);
        ovalue->it_interval_tv_nsec = (long)(pt->interval_ns % 1000000000ULL);
    }

    if (is_disarm)
    {
        /* 解武: 仅需原子状态清零，跳过后面的所有转换 */
        goto do_state_update;
    }

    /* 1b. timespec → ns 转换（纯算术） */
    if (int_sec != 0 || int_nsec != 0)
    {
        ret = timespec_to_ns(int_sec, int_nsec, &interval_ns);
        if (ret < 0)
            return ret;
    }

    ret = timespec_to_ns(val_sec, val_nsec, &value_ns);
    if (ret < 0)
        return ret;

    /* 1c. 获取当前单调时间 */
    now_ns = mk_time_now_ns();

    /* 1d. 处理 MK_TIMER_ABSTIME 绝对时间 → 相对偏移 */
    if (flags & MK_TIMER_ABSTIME)
    {
        if (pt->clock_id == CLOCK_MONOTONIC)
        {
            if (value_ns > now_ns)
                value_ns = value_ns - now_ns;
            else
                value_ns = 0;
        }
#if IS_ENABLED(CONFIG_RTC)
        else
        {
            /*
             * CLOCK_REALTIME 绝对时间:
             * rtc_read_time 可能涉及 I²C/SPI 硬件访问，耗时不可控，
             * 必须在 cpulock 外部完成。
             */
            mk_rtc_time_t rt;
            ret = rtc_read_time(&rt);
            if (ret < 0)
                return ret;

            long long cur_epoch = rtc_to_epoch(&rt);
            if (cur_epoch < 0)
                return -EINVAL;

            long long target_epoch = (long long)val_sec;
            long long delta_s = target_epoch - cur_epoch;
            long long delta_ns = (long long)val_nsec;

            if (delta_s > (long long)(UINT64_MAX / 1000000000ULL))
                value_ns = UINT64_MAX;
            else if (delta_s < 0)
                value_ns = 0;
            else
                value_ns = (uint64_t)delta_s * 1000000000ULL + (uint64_t)delta_ns;
        }
#else
        else
        {
            return -EINVAL;
        }
#endif
    }
    /* else: 相对时间模式，value_ns 已为相对纳秒数 */

do_state_update:
    /*
     * ============================================================
     * 阶段 2: 最小临界区 — 仅原子状态变更
     *
     * 必须在 cpulock 内完成的操作:
     * - mk_timer_stop:    防止 ISR 回调在状态变更中间触发旧定时器
     * - sem_count = 0: 防止 ISR 回调操作过时的通知计数
     * - interval_ns:   ISR 回调读取此值决定是否重装周期
     * - value_ns:      记录本次 arm 的时间基准
     * - flags:         记录 arm 标志
     *
     * mk_timer_start 在 cpulock 外部调用 — 其内部自行持有 cpulock。
     * ============================================================
     */
    status = mk_cpulock_lock();

    mk_timer_stop(&pt->timer);
    pt->sem_count = 0;

    if (is_disarm)
    {
        pt->flags = 0;
        pt->interval_ns = 0;
        pt->value_ns = 0;
    }
    else
    {
        pt->flags = flags;
        pt->interval_ns = interval_ns;
        pt->value_ns = value_ns;
    }

    mk_cpulock_set(status);

    /*
     * 启动定时器（cpulock 外部）。
     *
     * 统一使用 one-shot 模式:
     * - 单次定时器 (interval_ns == 0): 仅触发一次
     * - 周期定时器 (interval_ns > 0):  首次到期按 it_value，
     *   后续到期由回调 posix_timer_callback 按 it_interval 重装。
     */
    if (!is_disarm)
    {
        mk_timer_start(&pt->timer, value_ns);
    }

    return 0;
}

/* ================================================================
 * timer_gettime
 * ================================================================ */

/**
 * @brief 获取定时器剩余时间
 */
int mk_posix_timer_gettime(mk_posix_timer_t *pt, struct itimerspec *curr)
{
    mword_t status;

    if (!curr)
        return -EFAULT;

    status = mk_cpulock_lock();

    if (mk_timer_is_active(&pt->timer))
    {
        uint64_t now = mk_time_now_ns();
        uint64_t rem_ns = 0;
        if (pt->timer.expiry_ns > now)
            rem_ns = pt->timer.expiry_ns - now;

        curr->it_value_tv_sec  = (long)(rem_ns / 1000000000ULL);
        curr->it_value_tv_nsec = (long)(rem_ns % 1000000000ULL);
    }
    else
    {
        curr->it_value_tv_sec  = 0;
        curr->it_value_tv_nsec = 0;
    }

    curr->it_interval_tv_sec  = (long)(pt->interval_ns / 1000000000ULL);
    curr->it_interval_tv_nsec = (long)(pt->interval_ns % 1000000000ULL);

    mk_cpulock_set(status);
    return 0;
}

/* ================================================================
 * timer_delete
 * ================================================================ */

/**
 * @brief 删除定时器
 */
int mk_posix_timer_delete(mk_posix_timer_t *pt)
{
    bool_t need_resched = FALSE;
    mword_t status;
    int refs;

    status = mk_cpulock_lock();

    /*
     * 仅在最后一个 handle 被释放（handle_refs == 0）时标记对象
     * 为已销毁。若存在其他 handle，跳过定时器停止、哨兵设置和等待者唤醒。
     */
    refs = mk_kobject_handle_ref_val(&pt->kobj);
    if (refs == 0)
    {
        /* 1. 停止内核定时器，保证无后续回调 */
        mk_timer_stop(&pt->timer);

        /*
         * 2. 先设哨兵再强制唤醒，与 condvar/rwlock 的 kobj_type
         *    哨兵模式一致。等待者在 ret < 0 路径检测 sem_count < 0。
         */
        pt->sem_count = -1;

        while (!mk_slist_is_empty(&pt->wait_list))
        {
            mk_thread_t *th = container_of(mk_slist_first(&pt->wait_list), mk_thread_t, wait_node);
            if (mk_thread_force_wakeup(th))
                need_resched |= TRUE;
        }

        mk_cpulock_set(status);

        /* 3. 让出 CPU 使被唤醒的等待者有机会运行 */
        if (need_resched)
        {
            mk_thread_schedule();
        }
    }
    else
    {
        /*
         * 仍有其他 handle 引用此对象：不标记销毁，
         * 不唤醒等待者。底层对象保持正常运行。
         */
        mk_cpulock_set(status);
    }

    /* 4. 从全局 kobject 列表移除，引用计数归零时自动释放 */
    mk_kobject_list_remove(&pt->kobj);

    return 0;
}

/* ================================================================
 * timer_getoverrun
 * ================================================================ */

/**
 * @brief 查询并清零超限计数
 */
int mk_posix_timer_getoverrun(mk_posix_timer_t *pt)
{
    mword_t status;
    int overrun;

    status = mk_cpulock_lock();
    overrun = pt->overrun;
    pt->overrun = 0;
    mk_cpulock_set(status);

    return overrun;
}

/* ================================================================
 * timer_wait — 阻塞等待定时器到期
 * ================================================================ */

/**
 * @brief 阻塞等待定时器到期通知
 *
 * 遵循与 sem_wait_inner 相同的模式:
 * - 若 sem_count > 0 → 立即消耗并返回
 * - 否则 → 加入 wait_list，mk_schedule_timeout_ns 阻塞
 * - 被唤醒后根据 sem_count 判断唤醒原因
 */
int mk_posix_timer_wait(mk_posix_timer_t *pt, uint64_t timeout_ns)
{
    mk_thread_t *cur = mk_thread_get_current();
    mword_t status;
    int result;

    status = mk_cpulock_lock();

    /* 快速路径: 已有 pending 通知 */
    if (pt->sem_count > 0)
    {
        pt->sem_count--;
        mk_cpulock_set(status);
        return 0;
    }

    /* 非阻塞: 无通知，立即返回 */
    if (timeout_ns == 0)
    {
        mk_cpulock_set(status);
        return -ETIMEDOUT;
    }

    /*
     * 增加引用计数防止等待期间定时器被 mk_posix_timer_delete 释放内存。
     * 与 condvar/rwlock/mutex/semaphore 保持一致。
     */
    mk_kobject_ref_inc(&pt->kobj);

    /* 慢速路径: 加入等待队列，阻塞 */
    mk_wait_add_waiter_prio(&pt->wait_list, cur);

    {
        int64_t __ret = mk_schedule_timeout_ns(timeout_ns);

        /*
         * 异常唤醒：检测哨兵以区分销毁唤醒。
         * 与 mutex/condvar/rwlock/semaphore 保持一致。
         */
        if (__ret < 0)
        {
            mk_slist_del(&cur->wait_node);
            mk_slist_init(&cur->wait_node);
            mk_cpulock_set(status);
            if (pt->sem_count < 0)
                result = -EIDRM;
            else
                result = (int)__ret;
            goto out_release;
        }
    }

    /*
     * 被唤醒后继续执行。检查 sem_count 判断唤醒原因:
     * - sem_count > 0: 定时器到期通知
     * - sem_count < 0: 定时器已被删除 (sentinel)
     * - sem_count == 0: 超时
     */

    if (pt->sem_count > 0)
    {
        /* 被定时器到期唤醒 */
        pt->sem_count--;
        mk_slist_del(&cur->wait_node);
        mk_slist_init(&cur->wait_node);
        mk_cpulock_set(status);
        result = 0;
        goto out_release;
    }

    if (pt->sem_count < 0)
    {
        /* 定时器已被删除 */
        mk_cpulock_set(status);
        result = -EIDRM;
        goto out_release;
    }

    /* 超时唤醒 */
    mk_slist_del(&cur->wait_node);
    mk_slist_init(&cur->wait_node);
    mk_cpulock_set(status);
    result = -ETIMEDOUT;

out_release:
    mk_kobject_release_dec_and_check(&pt->kobj);
    return result;
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_posix_timer_create);
MK_EXPORT_SYMBOL(mk_posix_timer_settime);
MK_EXPORT_SYMBOL(mk_posix_timer_gettime);
MK_EXPORT_SYMBOL(mk_posix_timer_delete);
