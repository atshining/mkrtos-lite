/**
 * @file irq.h
 * @author ATShining (1358745329@qq.com)
 * @brief 中断管理模块
 * @version 0.1
 * @date 2023-09-29
 *
 * @copyright Copyright (c) 2023
 *
 */
#pragma once

#include <types.h>

typedef struct irq_entry
{
    int inx;
    void *priv;
    void (*irq_tigger_func)(struct irq_entry *irq);
} irq_entry_t;

#define IRQ_INVALID_NO ((umword_t)(-1))

/**
 * @brief 将 IRQ 表索引转换为 NVIC 中断号
 *
 * IRQ 表索引即为 CMSIS NVIC IRQ 号，0-based 从 IRQ0 开始。
 *
 * @param inx IRQ 表索引（0-based，对应外部中断）
 * @return int NVIC 中断号（与入参相同）
 */
static inline int irq_inx_to_nvic(int inx)
{
    return inx;
}

/**
 * @brief 将 CMSIS NVIC 中断号转换为 IRQ 表索引
 *
 * CMSIS NVIC IRQ 号已是 0-based（如 USART1_IRQn=37 = IRQ37），
 * 与 entry_handler 中 IPSR - CONFIG_USER_ISR_START_NO 计算结果一致，
 * 无需再减偏移。
 *
 * @param nvic_irq CMSIS NVIC 中断号
 * @return int IRQ 表索引（与入参相同）
 */
static inline int nvic_to_irq_inx(int nvic_irq)
{
    return nvic_irq;
}

/**
 * @brief 检查指定的 IRQ 索引是否可用（未被占用）
 *
 * @param inx IRQ 表索引
 * @return bool_t TRUE 表示可用
 */
bool_t irq_check_usability(int inx);

/**
 * @brief 分配一个 IRQ 并注册处理函数
 *
 * @param inx IRQ 表索引
 * @param priv 私有数据指针
 * @param irq_tigger_func 中断触发回调
 * @return bool_t TRUE 表示分配成功
 */
bool_t irq_alloc(int inx, void *priv,
                 void (*irq_tigger_func)(irq_entry_t *irq));

/**
 * @brief 释放一个 IRQ
 *
 * @param inx IRQ 表索引
 */
void irq_free(int inx);

/**
 * @brief 获取 IRQ 条目
 *
 * @param inx IRQ 表索引
 * @return irq_entry_t* IRQ 条目指针
 */
irq_entry_t *irq_get(int inx);

/**
 * @brief 使能指定 IRQ 的中断
 *
 * @param inx IRQ 表索引
 */
void irq_enable(int inx);

/**
 * @brief 禁止指定 IRQ 的中断
 *
 * @param inx IRQ 表索引
 */
void irq_disable(int inx);
