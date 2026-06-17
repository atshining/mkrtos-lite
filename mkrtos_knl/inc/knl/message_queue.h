/**
 * @file message_queue.h
 * @author ATShining (1358745329@qq.com)
 * @brief 消息队列 — 固定槽位内存池，支持超时收发、中断发送
 * @version 0.3
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 消息队列提供线程间（以及 ISR→线程）的数据传递机制：
 * - 创建时指定固定消息大小和最大消息数，一次性分配等大槽位内存池。
 * - 运行时零堆分配，ISR 安全，零碎片。
 * - 支持 mq_init() 静态初始化（外部传入内存）。
 * - 消息以 FIFO 顺序传递，等待队列按优先级排序。
 * - 发送方可阻塞等待槽位，接收方可阻塞等待消息，均支持超时。
 * - 发送数据超过配置的消息大小时返回 -EMSGSIZE。
 */
#pragma once

#include <types.h>
#include <kobject.h>
#include <slist.h>
#include <thread.h>

/**
 * @brief 消息队列结构体
 */
typedef struct message_queue
{
    kobject_t kobj;            //!< 内核对象
    size_t max_msgs;           //!< 最大消息数（0 = 仅受池槽位数限制）
    size_t msg_count;          //!< 当前消息数（(size_t)-1 = 已销毁哨兵）
    size_t msg_size;           //!< 每条消息的最大数据字节数
    size_t slot_size;          //!< 每个槽位总大小（含头部，已对齐）
    size_t pool_size;          //!< 内存池总大小（字节）
    size_t free_slots;         //!< 当前空闲槽位数
    uint8_t *pool;             //!< 内存池起始地址
    bool_t pool_is_external;   //!< TRUE = 外部传入内存（mq_init），FALSE = 内部分配（mq_create）
    slist_head_t msg_list;     //!< 消息链表 (FIFO)
    slist_head_t free_list;    //!< 空闲槽位链表
    slist_head_t recv_wait;    //!< 接收者等待队列 (按优先级降序)
    slist_head_t send_wait;    //!< 发送者等待队列 (按优先级降序)
} message_queue_t;

/**
 * @brief 计算单个槽位的总大小（含消息头部，4 字节对齐）
 *
 * @param msg_size 用户数据的最大字节数
 * @return 槽位总大小
 */
#define MQ_SLOT_SIZE(msg_size) \
    (((sizeof(slist_head_t) + sizeof(size_t) + (msg_size)) + 3) & ~((size_t)3))

/**
 * @brief 静态初始化消息队列（外部传入内存池）
 *
 * @param mq        指向静态分配的消息队列结构体
 * @param pool      内存池起始地址
 * @param pool_size 内存池大小（字节）。实际可用槽位数 = pool_size / slot_size。
 * @param max_msgs  最大消息数量（0 = 不限制，仅受池大小限制）
 * @param msg_size  每条消息的最大数据字节数
 *
 * 调用者负责保证 pool 的生命周期长于消息队列的使用周期。
 * 使用 mq_init() 初始化的队列应在不再使用时调用 mq_deinit() 清理。
 */
void mq_init(message_queue_t *mq, void *pool, size_t pool_size,
             size_t max_msgs, size_t msg_size);

/**
 * @brief 动态创建消息队列（内部分配内存池）
 *
 * 一次性分配消息队列结构体 + 内存池（max_msgs × slot_size）。
 * 运行时无额外堆分配，零碎片。
 *
 * @param max_msgs 最大消息数量
 * @param msg_size 每条消息的最大数据字节数
 * @return 成功返回消息队列指针，失败返回 NULL
 */
message_queue_t *mq_create(size_t max_msgs, size_t msg_size);

/**
 * @brief 销毁动态创建的消息队列
 *
 * 唤醒所有等待的收发线程（返回 -EIDRM），释放内部分配的内存池和结构体。
 * 仅对 mq_create() 创建的队列有效。
 */
void mq_destroy(message_queue_t *mq);

/**
 * @brief 清理静态初始化的消息队列
 *
 * 唤醒所有等待的收发线程（返回 -EIDRM）。
 * 不释放内存池（由调用者管理）。
 * 仅对 mq_init() 初始化的队列有效。
 */
void mq_deinit(message_queue_t *mq);

/**
 * @brief 发送消息（阻塞，永久等待）
 *
 * @param mq   消息队列
 * @param data 数据指针
 * @param size 数据大小（字节），必须 <= 配置的消息大小
 * @return 0 成功，-EMSGSIZE 数据超过消息大小上限，-EIDRM 队列已销毁
 */
int mq_send(message_queue_t *mq, const void *data, size_t size);

/**
 * @brief 发送消息，带超时（毫秒）
 *
 * @param timeout_ms 超时时间（毫秒），0 = 永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EMSGSIZE 数据超限，-EIDRM 队列已销毁
 */
int mq_send_timeout(message_queue_t *mq, const void *data, size_t size,
                    umword_t timeout_ms);

/**
 * @brief 发送消息，带纳秒超时
 *
 * @param timeout_ns 超时时间（纳秒），0 = 永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EMSGSIZE 数据超限，-EIDRM 队列已销毁
 */
int mq_send_timeout_ns(message_queue_t *mq, const void *data, size_t size,
                       uint64_t timeout_ns);

/**
 * @brief 尝试发送消息（非阻塞）
 *
 * @return 0 成功，-EAGAIN 无空闲槽位，-EMSGSIZE 数据超限
 */
int mq_try_send(message_queue_t *mq, const void *data, size_t size);

/**
 * @brief 从中断上下文发送消息（非阻塞，零堆分配，零碎片）
 *
 * 完全在预分配的固定槽位池内操作，ISR 安全。
 *
 * @return 0 成功，-EAGAIN 无空闲槽位，-EMSGSIZE 数据超限
 */
int mq_send_from_isr(message_queue_t *mq, const void *data, size_t size);

/**
 * @brief 接收消息（阻塞，永久等待）
 *
 * @param buf      接收缓冲区
 * @param buf_size 缓冲区大小
 * @return >0 接收到的数据字节数，-EIDRM 队列已销毁
 *
 * @note 若消息大于 buf_size，仅拷贝 buf_size 字节，返回值仍为原始消息大小。
 */
ssize_t mq_recv(message_queue_t *mq, void *buf, size_t buf_size);

/**
 * @brief 接收消息，带超时（毫秒）
 *
 * @param timeout_ms 超时时间（毫秒），0 = 永久等待
 * @return >0 接收到的数据字节数，-ETIMEDOUT 超时，-EIDRM 队列已销毁
 */
ssize_t mq_recv_timeout(message_queue_t *mq, void *buf, size_t buf_size,
                        umword_t timeout_ms);

/**
 * @brief 接收消息，带纳秒超时
 *
 * @param timeout_ns 超时时间（纳秒），0 = 永久等待
 * @return >0 接收到的数据字节数，-ETIMEDOUT 超时，-EIDRM 队列已销毁
 */
ssize_t mq_recv_timeout_ns(message_queue_t *mq, void *buf, size_t buf_size,
                           uint64_t timeout_ns);

/**
 * @brief 查询当前消息数
 */
size_t mq_get_count(message_queue_t *mq);

/**
 * @brief 查询空闲槽位数
 */
size_t mq_get_free_slots(message_queue_t *mq);
