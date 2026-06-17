
#pragma once

#include <slist.h>
#include <util.h>
#include <spinlock.h>

struct sched;
typedef struct sched sched_t;
#define PRIO_MAX CONFIG_PRIO_MAX

typedef struct scheduler
{
    sched_t *next_sche;                                        // 下一个调度对象
    sched_t *cur_sche;                                         // 当前的调度对象
    slist_head_t prio_list[PRIO_MAX];                          // 优先级链表
    umword_t bitmap[ROUND_UP(PRIO_MAX, sizeof(umword_t) * 8)]; // bitmap
    int max_prio;                                          // 当前优先级最大的队列号
    umword_t last_schedule_tick;                           // 上次调度时的 sys_tick_cnt
    spinlock_t lock;
} scheduler_t;

scheduler_t *scheduler_get_current(void);
void scheduler_init(void);
sched_t *scheduler_next(void);
bool_t scheduler_add(sched_t *node);
sched_t *scheduler_next_cpu(int cpu);
void scheduler_del(sched_t *node);
void scheduler_reset(void);

/**
 * @brief 检查当前线程时间片是否到期且同优先级有其他就绪线程
 * @return TRUE  需要强制重调度（时间片到期）
 * @return FALSE 无需重调度
 */
bool_t scheduler_timeslice_expired(void);

/**
 * @brief 检查同优先级是否存在其他就绪线程
 * @return TRUE  存在，当前线程应主动 yield
 * @return FALSE 仅当前线程在此优先级
 */
bool_t scheduler_same_prio_ready(void);
