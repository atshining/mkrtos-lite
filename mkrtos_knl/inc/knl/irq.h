#pragma once

#include <types.h>

typedef struct irq_entry
{
    int inx;
    void *priv;
    void (*irq_tigger_func)(struct irq_entry *irq);
} irq_entry_t;

#define IRQ_INVALID_NO ((umword_t)(-1))

bool_t irq_check_usability(int inx);
bool_t irq_alloc(int inx, void *priv,
                 void (*irq_tigger_func)(irq_entry_t *irq));
void irq_free(int inx);
irq_entry_t *irq_get(int inx);
