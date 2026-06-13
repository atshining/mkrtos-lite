
#pragma once

#include <slist.h>
#include <util.h>

#define PRIO_MAX WORD_BITS

#define SCHEDULER_DEBUG 0

typedef struct sched
{
    int prio;
    slist_head_t node;
} sched_t;

static void sched_init(sched_t *sche)
{
    slist_init(&sche->node);
    sche->prio = 0;
}

typedef struct scheduler
{
    umword_t sched_reset;                                      // 放到第一个方便汇编操作
    slist_head_t prio_list[PRIO_MAX];                          // 优先级链表
    umword_t bitmap[ROUND_UP(PRIO_MAX, sizeof(umword_t) * 8)]; // bitmap
    sched_t *cur_sche;                                         // 当前的调度对象
    uint8_t max_prio;                                          // 当前优先级最大的队列号
} scheduler_t;

scheduler_t *scheduler_get_current(void);
void scheduler_init(void);
sched_t *scheduler_next(void);
bool_t scheduler_add(sched_t *node);
bool_t scheduler_add_to_cpu(sched_t *node, int cpu);
sched_t *scheduler_next_cpu(int cpu);
void scheduler_del(sched_t *node);
void scheduler_reset(void);
