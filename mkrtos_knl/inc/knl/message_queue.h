/**
 * @file message_queue.h
 * @author ATShining (1358745329@qq.com)
 * @brief 消息队列 — 环形 FIFO，定长消息，支持超时收发、中断发送
 * @version 0.4
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 消息队列提供线程间（以及 ISR→线程）的定长数据传递机制：
 * - 创建时指定固定消息大小和最大消息数，一次性分配环形缓冲区。
 * - 运行时零堆分配，ISR 安全，零碎片，无消息头开销。
 * - 支持 mk_mq_init() 静态初始化（外部传入内存）。
 * - 消息以 FIFO 顺序传递，等待队列按优先级排序。
 * - 发送方可阻塞等待槽位，接收方可阻塞等待消息，均支持超时。
 * - 收发方保证每次传递的数据都是定长的（msg_size）。
 *   非定长数据传递由应用层自行定义协议。
 */
#pragma once

#include <types.h>
#include <kobject.h>
#include <slist.h>
#include <thread.h>

/**
 * @brief 消息队列结构体（环形 FIFO）
 */
typedef struct mk_message_queue
{
    mk_kobject_t    kobj;              //!< 内核对象
    size_t       max_msgs;          //!< 最大消息数（0 = 仅受容量限制）
    size_t       msg_count;         //!< 当前消息数（(size_t)-1 = 已销毁哨兵）
    size_t       msg_size;          //!< 每条消息的固定字节数（必须 > 0）
    size_t       pool_size;         //!< 内存池总大小（字节）
    size_t       capacity;          //!< 物理容量 = pool_size / msg_size
    size_t       head;              //!< FIFO 读索引 [0, capacity)
    size_t       tail;              //!< FIFO 写索引 [0, capacity)
    uint8_t     *pool;              //!< 环形缓冲区起始地址
    bool_t       pool_is_external;  //!< TRUE = 外部传入内存（mk_mq_init），FALSE = 内部分配（mk_mq_create）
    mk_slist_head_t recv_wait;         //!< 接收者等待队列 (按优先级降序)
    mk_slist_head_t send_wait;         //!< 发送者等待队列 (按优先级降序)
} mk_message_queue_t;

/**
 * @brief 静态初始化消息队列（外部传入内存池）
 *
 * @param mq        指向静态分配的消息队列结构体
 * @param pool      环形缓冲区起始地址
 * @param pool_size 缓冲区大小（字节）。实际容量 = pool_size / msg_size。
 * @param max_msgs  最大消息数量（0 = 不限制，仅受容量限制）
 * @param msg_size  每条消息的固定字节数（必须 > 0）
 * @return TRUE 成功，FALSE 参数无效（msg_size == 0 或 pool_size < msg_size）
 *
 * 调用者负责保证 pool 的生命周期长于消息队列的使用周期。
 * 使用 mk_mq_init() 初始化的队列应在不再使用时调用 mk_mq_deinit() 清理。
 */
bool_t mk_mq_init(mk_message_queue_t *mq, void *pool, size_t pool_size,
               size_t max_msgs, size_t msg_size);

/**
 * @brief 动态创建消息队列（内部分配环形缓冲区）
 *
 * 一次性分配消息队列结构体 + 环形缓冲区（max_msgs × msg_size）。
 * 运行时无额外堆分配，零碎片。
 *
 * @param max_msgs 最大消息数量
 * @param msg_size 每条消息的固定字节数（必须 > 0）
 * @return 成功返回消息队列指针，失败返回 NULL
 */
mk_message_queue_t *mk_mq_create(size_t max_msgs, size_t msg_size);

/**
 * @brief 创建/打开命名消息队列（跨进程共享）
 *
 * 若 @p name 已注册为 message_queue 类型，则返回已存在的队列（引用计数+1），
 * 并通过 @p existed 告知调用者。
 *
 * @param name     名称（最多 31 字符），用作全局标识
 * @param max_msgs 最大消息数量
 * @param msg_size 每条消息的固定字节数（必须 > 0）
 * @param existed  输出：TRUE=对象已存在，FALSE=新创建
 * @return 成功返回消息队列指针，失败返回 NULL
 */
mk_message_queue_t *mk_mq_create_named(const char *name, size_t max_msgs,
                                  size_t msg_size, bool_t *existed);

/**
 * @brief 销毁动态创建的消息队列
 *
 * 唤醒所有等待的收发线程（返回 -EIDRM），释放内部分配的缓冲区和结构体。
 * 仅对 mk_mq_create() 创建的队列有效。
 */
void mk_mq_destroy(mk_message_queue_t *mq);

/**
 * @brief 清理静态初始化的消息队列
 *
 * 唤醒所有等待的收发线程（返回 -EIDRM）。
 * 不释放缓冲区（由调用者管理）。
 * 仅对 mk_mq_init() 初始化的队列有效。
 */
void mk_mq_deinit(mk_message_queue_t *mq);

/**
 * @brief 发送消息（阻塞，永久等待）
 *
 * 拷贝 msg_size 字节到环形缓冲区。
 *
 * @param mq   消息队列
 * @param data 数据指针（至少 msg_size 字节）
 * @return 0 成功，-EIDRM 队列已销毁
 */
int mk_mq_send(mk_message_queue_t *mq, const void *data);

/**
 * @brief 发送消息，带超时（毫秒）
 *
 * @param timeout_ms 超时时间（毫秒）。0=不等待，MK_WAIT_FOREVER=永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EIDRM 队列已销毁
 */
int mk_mq_send_timeout(mk_message_queue_t *mq, const void *data,
                    umword_t timeout_ms);

/**
 * @brief 发送消息，带纳秒超时
 *
 * @param timeout_ns 超时时间（纳秒）。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return 0 成功，-ETIMEDOUT 超时，-EIDRM 队列已销毁
 */
int mk_mq_send_timeout_ns(mk_message_queue_t *mq, const void *data,
                       uint64_t timeout_ns);

/**
 * @brief 尝试发送消息（非阻塞）
 *
 * @return 0 成功，-EAGAIN 队列满
 */
int mk_mq_try_send(mk_message_queue_t *mq, const void *data);

/**
 * @brief 从中断上下文发送消息（非阻塞，零堆分配，零碎片）
 *
 * 完全在预分配环形缓冲区内操作，ISR 安全。
 *
 * @return 0 成功，-EAGAIN 队列满
 */
int mk_mq_send_from_isr(mk_message_queue_t *mq, const void *data);

/**
 * @brief 接收消息（阻塞，永久等待）
 *
 * 从环形缓冲区拷贝 msg_size 字节到 buf。
 *
 * @param buf 接收缓冲区（至少 msg_size 字节）
 * @return msg_size 成功，-EIDRM 队列已销毁
 */
ssize_t mk_mq_recv(mk_message_queue_t *mq, void *buf);

/**
 * @brief 接收消息，带超时（毫秒）
 *
 * @param timeout_ms 超时时间（毫秒）。0=不等待，MK_WAIT_FOREVER=永久等待
 * @return msg_size 成功，-ETIMEDOUT 超时，-EIDRM 队列已销毁
 */
ssize_t mk_mq_recv_timeout(mk_message_queue_t *mq, void *buf,
                        umword_t timeout_ms);

/**
 * @brief 接收消息，带纳秒超时
 *
 * @param timeout_ns 超时时间（纳秒）。0=不等待，MK_WAIT_FOREVER_NS=永久等待
 * @return msg_size 成功，-ETIMEDOUT 超时，-EIDRM 队列已销毁
 */
ssize_t mk_mq_recv_timeout_ns(mk_message_queue_t *mq, void *buf,
                           uint64_t timeout_ns);

/**
 * @brief 查询当前消息数
 */
size_t mk_mq_get_count(mk_message_queue_t *mq);

/**
 * @brief 查询空闲槽位数
 */
size_t mk_mq_get_free_slots(mk_message_queue_t *mq);
