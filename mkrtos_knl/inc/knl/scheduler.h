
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
    spinlock_t lock;
} scheduler_t;

scheduler_t *scheduler_get_current(void);
void scheduler_init(void);
sched_t *scheduler_next(void);
bool_t scheduler_add(sched_t *node);
sched_t *scheduler_next_cpu(int cpu);
void scheduler_del(sched_t *node);
void scheduler_reset(void);
