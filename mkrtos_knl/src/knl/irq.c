/**
 * @file irq.c
 * @author ATShining (1358745329@qq.com)
 * @brief
 * @version 0.1
 * @date 2023-09-29
 *
 * @copyright Copyright (c) 2023
 *
 */
#include <arch.h>
#include <types.h>
#include <kobject.h>
#include <thread.h>
#include <ref.h>
#include <auto_call.h>
#include <irq.h>
#include <printk.h>
#include <spinlock.h>
#include <assert.h>

static mk_spinlock_t lock;
static mk_irq_entry_t irqs[CONFIG_IRQ_REG_TAB_SIZE] = {0};
static void irq_tigger(mk_irq_entry_t *irq);

/**
 * @brief 检查指定的irq号是否可用
 *
 * @param inx
 * @return bool_t
 */
bool_t mk_irq_check_usability(int inx)
{
    if (inx >= CONFIG_IRQ_REG_TAB_SIZE)
    {
        return FALSE;
    }
    return irqs[inx].mk_irq_trigger_func == NULL;
}
/**
 * @brief 分配一个可用的irq
 *
 * @param inx
 * @param irq
 * @param mk_irq_trigger_func
 * @return bool_t
 */
bool_t mk_irq_alloc(int inx, void *priv, void (*mk_irq_trigger_func)(mk_irq_entry_t *irq))
{
    umword_t status = mk_spinlock_lock(&lock);

    if (irqs[inx].mk_irq_trigger_func != NULL)
    {
        mk_spinlock_set(&lock, status);
        return FALSE;
    }
    irqs[inx].priv = priv;
    irqs[inx].inx = inx;
    irqs[inx].mk_irq_trigger_func = mk_irq_trigger_func;
    mk_spinlock_set(&lock, status);
    return TRUE;
}
/**
 * @brief 释放一个irq
 *
 * @param inx
 */
void mk_irq_free(int inx)
{
    assert(inx < CONFIG_IRQ_REG_TAB_SIZE);
    umword_t status = mk_spinlock_lock(&lock);
    irqs[inx].mk_irq_trigger_func = NULL;
    mk_spinlock_set(&lock, status);
}
/**
 * @brief 获取一个irq
 *
 * @param inx
 * @return mk_irq_entry_t*
 */
mk_irq_entry_t *mk_irq_get(int inx)
{
    assert(inx < CONFIG_IRQ_REG_TAB_SIZE);
    return &irqs[inx];
}

/**
 * @brief 使能指定 IRQ 的中断
 *
 * @param inx IRQ 表索引
 */
void mk_irq_enable(int inx)
{
    assert(inx < CONFIG_IRQ_REG_TAB_SIZE);
    mk_arch_enable_irq(inx);
}

/**
 * @brief 禁止指定 IRQ 的中断
 *
 * @param inx IRQ 表索引
 */
void mk_irq_disable(int inx)
{
    assert(inx < CONFIG_IRQ_REG_TAB_SIZE);
    mk_arch_disable_irq(inx);
}
/**
 * @brief 中断的入口函数
 *
 */
__USED void entry_handler(void)
{
    umword_t isr_no = arch_get_irq_hard_num();

    isr_no -= CONFIG_USER_ISR_START_NO; //!< 系统用的irq偏移
    if (isr_no >= CONFIG_IRQ_REG_TAB_SIZE)
    {
        assert(isr_no < CONFIG_IRQ_REG_TAB_SIZE);
    }
    if (!mk_irq_check_usability(isr_no))
    {
        if (irqs[isr_no].mk_irq_trigger_func)
        {
            irqs[isr_no].mk_irq_trigger_func(&irqs[isr_no]);
        }
    }
    else
    {
        mk_arch_disable_irq(isr_no);
    }
}
