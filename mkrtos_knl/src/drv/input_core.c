/**
 * @file input_core.c
 * @author ATShining (1358745329@qq.com)
 * @brief Input 子系统核心实现 — 设备管理、事件缓冲、阻塞/非阻塞 IO、chardev 集成
 * @version 0.2
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <input_core.h>
#include <fcntl.h>
#include <err.h>
#include <poll.h>
#include <string.h>
#include <auto_call.h>
#include <mutex.h>
#include <uaccess.h>

/**
 * @brief 全局输入设备链表（由 input_dev_list_lock 保护）
 */
static mk_slist_head_t input_dev_list = SLIST_HEAD_INIT(input_dev_list);

/**
 * @brief 全局输入设备链表互斥锁
 */
static mk_mutex_t input_dev_list_lock;

/* ================================================================
 * Chardev 操作前向声明
 * ================================================================ */

static int  input_chardev_open(void *priv, int flags);
static int  input_chardev_close(void *priv);
static int  input_chardev_write(void *priv, const uint8_t *buf,
                                size_t len, int flags);
static int  input_chardev_read(void *priv, uint8_t *buf, size_t len,
                               int flags);
static int  input_chardev_ioctl(void *priv, int cmd, void *arg);
static int  input_chardev_poll(void *priv, int events);

/**
 * @brief Input chardev 操作接口表 (所有输入设备共享)
 */
static const mk_chardev_ops_t input_chardev_ops = {
    .open  = input_chardev_open,
    .close = input_chardev_close,
    .write = input_chardev_write,
    .read  = input_chardev_read,
    .ioctl = input_chardev_ioctl,
    .poll  = input_chardev_poll,
};

/* ================================================================
 * 环形缓冲区辅助函数
 * ================================================================ */

/**
 * @brief 向环形缓冲区写入一个事件
 *
 * 生产者：驱动通过 mk_input_report_event() 或用户空间
 * write() 调用。如果缓冲区满，最旧的事件会被覆盖。
 *
 * @return 0 成功，-EINVAL 设备无效
 */
static int input_ringbuf_put(mk_input_dev_t *dev, const mk_input_event_t *ev)
{
    if (!dev || !dev->ev_buf || dev->buf_size <= 0)
    {
        return -EINVAL;
    }

    if (dev->count >= dev->buf_size)
    {
        /*
         * 缓冲区满：覆盖最旧的事件
         * 推进 tail 丢弃旧数据，为新产品腾出空间
         */
        dev->tail = (dev->tail + 1) % dev->buf_size;
        dev->count--;
    }

    dev->ev_buf[dev->head] = *ev;
    dev->head = (dev->head + 1) % dev->buf_size;
    dev->count++;

    return 0;
}

/**
 * @brief 从环形缓冲区读取一个事件
 *
 * 消费者：用户空间通过 chardev read() 调用。
 *
 * @param ev 输出事件指针
 * @return 0 成功，-EAGAIN 缓冲区空
 */
static int input_ringbuf_get(mk_input_dev_t *dev, mk_input_event_t *ev)
{
    if (!dev || !dev->ev_buf || dev->buf_size <= 0)
    {
        return -EINVAL;
    }

    if (dev->count <= 0)
    {
        return -EAGAIN;
    }

    *ev = dev->ev_buf[dev->tail];
    dev->tail = (dev->tail + 1) % dev->buf_size;
    dev->count--;

    return 0;
}

/* ================================================================
 * 设备注册与查找
 * ================================================================ */

int mk_input_dev_register(mk_input_dev_t *dev)
{
    mk_input_dev_t *exist;
    int ret = 0;

    if (!dev || !dev->name || !dev->ev_buf || dev->buf_size <= 0)
    {
        return -EINVAL;
    }

    mk_mutex_lock(&input_dev_list_lock);

    /* 检查重名 */
    mk_slist_foreach(exist, &input_dev_list, node)
    {
        if (exist->name && dev->name &&
            strcmp(exist->name, dev->name) == 0)
        {
            ret = -EEXIST;
            goto out;
        }
    }

    /* 初始化锁 */
    mk_spinlock_init(&dev->lock);
    mk_ref_counter_init(&dev->ref);

    /* 信号量由驱动通过 mk_input_dev_enable_blocking() 单独初始化 */
    dev->blocking_ready = FALSE;

    /* 初始化环形缓冲区 */
    dev->head  = 0;
    dev->tail  = 0;
    dev->count = 0;

    /* 设置并注册内嵌 chardev */
    dev->dev.name = dev->name;
    dev->dev.priv = dev;
    dev->dev.ops  = &input_chardev_ops;
    dev->dev.flags = 0;

    ret = mk_chardev_register(&dev->dev);
    if (ret < 0)
    {
        goto out;
    }

    /* 加入全局链表 */
    INIT_SLIST_HEAD(&dev->node);
    mk_slist_add_append(&input_dev_list, &dev->node);

out:
    mk_mutex_unlock(&input_dev_list_lock);
    return ret;
}

mk_input_dev_t *mk_input_dev_find(const char *name)
{
    mk_input_dev_t *dev;
    mk_input_dev_t *found = NULL;

    if (!name)
    {
        return NULL;
    }

    mk_mutex_lock(&input_dev_list_lock);

    mk_slist_foreach(dev, &input_dev_list, node)
    {
        if (dev->name && strcmp(dev->name, name) == 0)
        {
            found = dev;
            mk_ref_counter_inc(&found->ref);
            break;
        }
    }

    mk_mutex_unlock(&input_dev_list_lock);
    return found;
}

int mk_input_dev_unregister(mk_input_dev_t *dev)
{
    mk_input_dev_t *iter;
    bool_t found = FALSE;

    if (!dev)
    {
        return -EINVAL;
    }

    mk_mutex_lock(&input_dev_list_lock);

    /* 验证设备确实在全局链表中 */
    mk_slist_foreach(iter, &input_dev_list, node)
    {
        if (iter == dev)
        {
            found = TRUE;
            break;
        }
    }

    if (!found)
    {
        mk_mutex_unlock(&input_dev_list_lock);
        return -ENOENT;
    }

    /* 从全局链表移除 */
    mk_slist_del(&dev->node);

    mk_mutex_unlock(&input_dev_list_lock);

    /* 注销内嵌 chardev */
    return mk_chardev_unregister(&dev->dev);
}

void mk_input_dev_put(mk_input_dev_t *dev)
{
    if (!dev)
    {
        return;
    }

    mk_ref_counter_dec(&dev->ref);
}

/* ================================================================
 * 事件上报 (驱动侧 API)
 * ================================================================ */

int mk_input_report_event(mk_input_dev_t *dev, uint16_t type,
                       uint16_t code, int32_t value)
{
    mk_input_event_t ev;
    int ret;
    mword_t s;

    if (!dev)
    {
        return -EINVAL;
    }

    ev.type  = type;
    ev.code  = code;
    ev.value = value;

    s = mk_spinlock_lock(&dev->lock);
    ret = input_ringbuf_put(dev, &ev);

    /* 通知 poll 等待者有数据到达 */
    if (ret == 0)
    {
        mk_chardev_poll_notify(&dev->dev);
    }

    mk_spinlock_set(&dev->lock, s);

    /*
     * 写入成功且阻塞模式已启用 → 唤醒等待线程。
     * mk_sem_post 必须在 spinlock 之外调用。
     */
    if (ret == 0 && dev->blocking_ready)
    {
        mk_sem_post(&dev->read_sem);
    }

    return ret;
}

int mk_input_report_syn(mk_input_dev_t *dev)
{
    return mk_input_report_event(dev, EV_SYN, 0, 0);
}

/**
 * @brief 启用阻塞读取模式
 *
 * 初始化内部信号量，之后 read() 可在无事件时阻塞等待。
 */
void mk_input_dev_enable_blocking(mk_input_dev_t *dev)
{
    if (!dev)
    {
        return;
    }

    mk_sem_init(&dev->read_sem, 0, 1);
    dev->blocking_ready = TRUE;
}

/* ================================================================
 * Chardev 操作实现
 * ================================================================ */

static int input_chardev_open(void *priv, int flags)
{
    (void)flags;
    if (!priv)
    {
        return -EINVAL;
    }
    return 0;
}

static int input_chardev_close(void *priv)
{
    (void)priv;
    return 0;
}

/**
 * @brief 读操作 — 返回一个输入事件
 *
 * - flags == 0 且 blocking_ready 为 TRUE (阻塞模式):
 *   无事件时通过 mk_sem_wait 阻塞等待，直到驱动上报事件唤醒。
 * - flags == 0 且 blocking_ready 为 FALSE (未初始化阻塞支持):
 *   回退为非阻塞，无事件返回 -EAGAIN。
 * - flags & O_NONBLOCK: 立即返回，无事件时返回 -EAGAIN。
 *
 * @return sizeof(mk_input_event_t) 成功，负值失败
 */
static int input_chardev_read(void *priv, uint8_t *buf, size_t len,
                              int flags)
{
    mk_input_dev_t *dev = (mk_input_dev_t *)priv;
    mk_input_event_t ev;
    int ret;
    mword_t s;

    if (!dev || !buf)
    {
        return -EINVAL;
    }

    if (len < sizeof(mk_input_event_t))
    {
        return -EINVAL;
    }

    /* 循环直到读取到事件或非阻塞模式下缓冲区为空 */
    while (1)
    {
        s = mk_spinlock_lock(&dev->lock);
        ret = input_ringbuf_get(dev, &ev);
        mk_spinlock_set(&dev->lock, s);

        if (ret == 0)
        {
            /* 成功读取一个事件 */
            memcpy(buf, &ev, sizeof(mk_input_event_t));
            return sizeof(mk_input_event_t);
        }

        /* 缓冲区空 — 检查是否应放弃等待 */
        if ((flags & O_NONBLOCK) || !dev->blocking_ready)
        {
            return -EAGAIN;
        }

        /*
         * 阻塞模式：等待事件到达。
         * mk_sem_wait 在线程阻塞时会自行恢复中断 → 驱动可继续产生事件。
         * 被 mk_sem_post 唤醒后重新检查 count。
         */
        mk_sem_wait(&dev->read_sem);
    }
}

/**
 * @brief 写操作 — 注入事件到输入设备
 *
 * 用于测试/调试目的，将用户空间构造的事件注入缓冲区。
 * 写入数据必须为一个完整的 mk_input_event_t。
 *
 * @return sizeof(mk_input_event_t) 成功，负值失败
 */
static int input_chardev_write(void *priv, const uint8_t *buf,
                               size_t len, int flags)
{
    mk_input_dev_t *dev = (mk_input_dev_t *)priv;
    const mk_input_event_t *ev;
    int ret;
    mword_t s;

    (void)flags;

    if (!dev || !buf)
    {
        return -EINVAL;
    }

    if (len < sizeof(mk_input_event_t))
    {
        return -EINVAL;
    }

    ev = (const mk_input_event_t *)buf;

    s = mk_spinlock_lock(&dev->lock);
    ret = input_ringbuf_put(dev, ev);

    if (ret == 0)
    {
        mk_chardev_poll_notify(&dev->dev);
    }

    mk_spinlock_set(&dev->lock, s);

    if (ret == 0)
    {
        if (dev->blocking_ready)
        {
            mk_sem_post(&dev->read_sem);
        }
        return sizeof(mk_input_event_t);
    }

    return ret;
}

static int input_chardev_ioctl(void *priv, int cmd, void *arg)
{
    mk_input_dev_t *dev = (mk_input_dev_t *)priv;

    if (!dev)
    {
        return -EINVAL;
    }

    switch (cmd)
    {
    case MK_INPUT_IOC_GET_INFO:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(mk_input_info_t)))
            return -EFAULT;
        memcpy(arg, &dev->info, sizeof(mk_input_info_t));
        return 0;

    case MK_INPUT_IOC_SET_ABS_RANGE:
    {
        const uint16_t *range;

        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, arg, 4 * sizeof(uint16_t)))
            return -EFAULT;
        range = (const uint16_t *)arg;

        /*
         * 验证范围: max > min
         * 至少设置 X 和 Y 两对范围
         */
        if (range[1] <= range[0] || range[3] <= range[2])
        {
            return -EINVAL;
        }

        mword_t s = mk_spinlock_lock(&dev->lock);
        dev->info.abs_min[0] = range[0];
        dev->info.abs_max[0] = range[1];
        dev->info.abs_min[1] = range[2];
        dev->info.abs_max[1] = range[3];
        mk_spinlock_set(&dev->lock, s);

        return 0;
    }

    default:
        return -ENOSYS;
    }
}

/**
 * @brief poll 操作 — 检查数据就绪状态
 *
 * 环形缓冲区中有事件时，返回 POLLIN。
 */
static int input_chardev_poll(void *priv, int events)
{
    mk_input_dev_t *dev = (mk_input_dev_t *)priv;
    int revents = 0;
    mword_t s;

    if (!dev)
    {
        return POLLERR;
    }

    s = mk_spinlock_lock(&dev->lock);

    if (events & POLLIN)
    {
        if (dev->count > 0)
        {
            revents |= POLLIN;
        }
    }

    mk_spinlock_set(&dev->lock, s);

    return revents;
}

/* ================================================================
 * 子系统初始化
 * ================================================================ */

/**
 * @brief Input 核心层初始化
 *
 * 设备由驱动层通过 mk_input_dev_register() 注册，
 * 核心层自身无需额外初始化。
 */
static void input_core_init(void)
{
    mk_mutex_init(&input_dev_list_lock);
}

MK_INIT_ONBOOT(input_core_init);

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_input_dev_register);
MK_EXPORT_SYMBOL(mk_input_dev_unregister);
MK_EXPORT_SYMBOL(mk_input_report_event);
MK_EXPORT_SYMBOL(mk_input_report_syn);
