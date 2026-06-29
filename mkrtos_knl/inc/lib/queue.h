#pragma once

#include "types.h"

typedef struct mk_queue
{
    uint8_t *m;
    int front;
    int rear;
    int size;
} mk_queue_t;

void mk_q_init(mk_queue_t *q, uint8_t *data, int size);
int mk_q_empty(mk_queue_t *q);
int mk_q_enqueue(mk_queue_t *q, uint8_t e);
int mk_q_dequeue(mk_queue_t *q, uint8_t *e);
int mk_q_queue_len(mk_queue_t *q);
