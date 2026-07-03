/**
 * @file chardev.h
 * @author ATShining (1358745329@qq.com)
 * @brief 字符设备框架 - 极简设备抽象层
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <spinlock.h>
#include <wait.h>
#include <util.h>
#include <ref.h>

/**
 * @brief 字符设备操作接口
 */
typedef struct mk_chardev_ops
{
    int (*open)(void *priv, int flags);                                   //!< 打开设备
    int (*close)(void *priv);                                             //!< 关闭设备
    int (*write)(void *priv, const uint8_t *buf, size_t len, int flags);  //!< 写数据
    int (*read)(void *priv, uint8_t *buf, size_t len, int flags);         //!< 读数据
    int (*ioctl)(void *priv, int cmd, void *arg);                         //!< 控制命令
    int (*poll)(void *priv, int events);                                   //!< 查询设备就绪状态
} mk_chardev_ops_t;

/**
 * @brief 字符设备
 */
typedef struct mk_chardev
{
    mk_slist_head_t node;          //!< 全局设备链表节点
    const char *name;           //!< 设备名称
    void *priv;                 //!< 私有数据（如 USART_TypeDef*）
    const mk_chardev_ops_t *ops;   //!< 操作接口
    mk_spinlock_t lock;            //!< 设备锁
    mk_ref_counter_t ref;          //!< 引用计数 (find/put 生命周期管理)
    mk_atomic_t open_count;        //!< open/close 配对计数，0=未打开，首次打开调驱动open，末次关闭调驱动close
    mk_slist_head_t poll_waiters;  //!< poll() 等待者链表 (mk_poll_waiter_t)
    int flags;                  //!< 打开标志（O_NONBLOCK 等）
} mk_chardev_t;

/**
 * @brief 注册字符设备
 *
 * 内部持有 chardev_list_lock mutex 保护链表并发访问。
 *
 * @param dev 设备指针
 * @return int 0成功，负值失败
 */
int mk_chardev_register(mk_chardev_t *dev);

/**
 * @brief 注销字符设备
 *
 * 从全局设备链表中移除设备。调用者需确保引用计数为 0。
 *
 * @param dev 设备指针
 * @return int 0成功，负值失败
 */
int mk_chardev_unregister(mk_chardev_t *dev);

/**
 * @brief 释放字符设备引用
 *
 * 对应 mk_chardev_find 获取的引用。每次 find 成功后必须配对调用 put。
 *
 * @param dev 设备指针（可为 NULL）
 */
void mk_chardev_put(mk_chardev_t *dev);

/**
 * @brief 按名称查找字符设备
 *
 * 内部持有 chardev_list_lock mutex 保护链表遍历，
 * 成功时递增引用计数。调用者使用完毕后必须调用 mk_chardev_put。
 *
 * @param name 设备名称
 * @return mk_chardev_t* 找到返回设备指针，否则返回NULL
 */
mk_chardev_t *mk_chardev_find(const char *name);

/**
 * @brief 打开字符设备
 *
 * 将 flags 存入设备，并调用驱动的 open 回调（若存在）。
 * 对于直接使用 chardev API（不通过 VFS）的场景，必须先调用此函数设置模式。
 *
 * @param dev 设备指针
 * @param flags 打开标志（O_NONBLOCK 等）
 * @return int 0成功，负值失败
 */
int mk_chardev_open(mk_chardev_t *dev, int flags);

/**
 * @brief 关闭字符设备
 *
 * 重置 flags，并调用驱动的 close 回调（若存在）以释放资源。
 *
 * @param dev 设备指针
 * @return int 0成功，负值失败
 */
int mk_chardev_close(mk_chardev_t *dev);

/**
 * @brief 向字符设备写数据
 *
 * 根据 flags 参数决定行为：
 * - flags=0（阻塞）：不忙等，等待硬件就绪后写入
 * - flags & O_NONBLOCK：立即返回，若无法写入则返回 -EAGAIN
 *
 * @param dev 设备指针
 * @param buf 数据缓冲区
 * @param len 数据长度
 * @param flags 模式标志
 * @return int 实际写入字节数，负值表示错误
 */
int mk_chardev_write(mk_chardev_t *dev, const uint8_t *buf, size_t len, int flags);

/**
 * @brief 从字符设备读数据
 *
 * 根据 flags 参数决定行为：
 * - flags=0（阻塞）：无数据时阻塞等待
 * - flags & O_NONBLOCK：立即返回，无数据时返回 0
 *
 * @param dev 设备指针
 * @param buf 数据缓冲区
 * @param len 期望读取长度
 * @param flags 模式标志
 * @return int 实际读取字节数，负值表示错误
 */
int mk_chardev_read(mk_chardev_t *dev, uint8_t *buf, size_t len, int flags);

/**
 * @brief 字符设备 IO 控制
 *
 * @param dev 设备指针
 * @param cmd 命令
 * @param arg 参数
 * @return int 0成功，负值失败
 */
int mk_chardev_ioctl(mk_chardev_t *dev, int cmd, void *arg);

/**
 * @brief 获取第一个字符设备（用于遍历）
 *
 * 递增返回设备的引用计数。调用者推进到下一个设备时必须调用
 * mk_chardev_put 释放前一个设备的引用。
 *
 * @return mk_chardev_t* 第一个设备，列表为空返回 NULL
 */
mk_chardev_t *mk_chardev_first(void);

/**
 * @brief 获取下一个字符设备（用于遍历）
 *
 * 递增返回设备的引用计数。调用者推进到下一个设备时必须调用
 * mk_chardev_put 释放前一个设备的引用。
 *
 * @param dev 当前设备
 * @return mk_chardev_t* 下一个设备，到达末尾返回 NULL
 */
mk_chardev_t *mk_chardev_next(mk_chardev_t *dev);

/**
 * @brief 查询字符设备就绪状态
 *
 * 调用驱动的 poll 回调检查设备 I/O 就绪状态。
 * 若驱动未实现 poll 回调，默认返回 events & (POLLIN | POLLOUT)
 * （即设备始终就绪）。
 *
 * @param dev 设备指针
 * @param events 请求的事件掩码 (POLLIN / POLLOUT)
 * @return int 就绪的事件掩码（可包含 POLLERR）
 */
int mk_chardev_poll(mk_chardev_t *dev, int events);

/**
 * @brief 通知 poll 等待者设备有数据到达
 *
 * 遍历 dev->poll_waiters 链表，对每个等待者调用
 * mk_thread_signal_wakeup() 唤醒其所属线程。
 * ISR 安全（内部持有 cpulock）。
 *
 * @param dev 设备指针
 * @return TRUE  至少有一个等待者被唤醒，需要上下文切换
 * @return FALSE 无等待者或无需重新调度
 */
bool_t mk_chardev_poll_notify(mk_chardev_t *dev);
