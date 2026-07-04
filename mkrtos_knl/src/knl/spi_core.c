/**
 * @file spi_core.c
 * @author ATShining (1358745329@qq.com)
 * @brief SPI 子系统核心实现 — 总线管理、传输状态机、chardev 集成
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <spi_core.h>
#include <atomics.h>
#include <uaccess.h>
#include <fcntl.h>
#include <err.h>
#include <poll.h>
#include <string.h>
#include <thread.h>
#include <util.h>
#include <auto_call.h>
#include <uaccess.h>

/**
 * @brief 全局 SPI 总线链表（由 spi_bus_list_lock 保护）
 */
static mk_slist_head_t spi_bus_list = SLIST_HEAD_INIT(spi_bus_list);

/**
 * @brief 全局 SPI 总线链表互斥锁
 */
static mk_mutex_t spi_bus_list_lock;

/* ================================================================
 * Chardev 操作前向声明（定义见文件末尾）
 * ================================================================ */

static int  spi_chardev_open(void *priv, int flags);
static int  spi_chardev_close(void *priv);
static int  spi_chardev_write(void *priv, const uint8_t *buf,
                               size_t len, int flags);
static int  spi_chardev_read(void *priv, uint8_t *buf, size_t len,
                              int flags);
static int  spi_chardev_ioctl(void *priv, int cmd, void *arg);
static int  spi_chardev_poll(void *priv, int events);

/**
 * @brief SPI chardev 操作接口表（所有 SPI 总线共享）
 */
static const mk_chardev_ops_t spi_chardev_ops = {
    .open  = spi_chardev_open,
    .close = spi_chardev_close,
    .write = spi_chardev_write,
    .read  = spi_chardev_read,
    .ioctl = spi_chardev_ioctl,
    .poll  = spi_chardev_poll,
};

/* ================================================================
 * 总线注册与查找
 * ================================================================ */

int mk_spi_bus_register(mk_spi_bus_t *bus)
{
    mk_spi_bus_t *exist;
    int ret = 0;

    if (!bus || !bus->name || !bus->ops)
    {
        return -EINVAL;
    }

    mk_mutex_lock(&spi_bus_list_lock);

    /* 检查重复 bus_id */
    mk_slist_foreach(exist, &spi_bus_list, node)
    {
        if (exist->bus_id == bus->bus_id)
        {
            ret = -EEXIST;
            goto out;
        }
    }

    /* 检查重复名称 */
    mk_slist_foreach(exist, &spi_bus_list, node)
    {
        if (exist->name && bus->name &&
            strcmp(exist->name, bus->name) == 0)
        {
            ret = -EEXIST;
            goto out;
        }
    }

    /* 初始化 mutex */
    mk_mutex_init(&bus->lock);
    mk_ref_counter_init(&bus->ref);
    bus->in_progress = FALSE;
    bus->irq_mode = 0; /* 默认轮询模式 */

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    mk_sem_init(&bus->transfer_done, 0, 1);
#endif

    /* 设置并注册内嵌 chardev */
    bus->dev.name = bus->name;
    bus->dev.priv = bus;
    bus->dev.ops = &spi_chardev_ops;
    bus->dev.flags = 0;
    ret = mk_chardev_register(&bus->dev);
    if (ret < 0)
    {
        goto out;
    }

    /* 加入全局列表 */
    INIT_SLIST_HEAD(&bus->node);
    mk_slist_add_append(&spi_bus_list, &bus->node);

out:
    mk_mutex_unlock(&spi_bus_list_lock);
    return ret;
}

mk_spi_bus_t *mk_spi_bus_find(int bus_id)
{
    mk_spi_bus_t *bus;
    mk_spi_bus_t *found = NULL;

    mk_mutex_lock(&spi_bus_list_lock);

    mk_slist_foreach(bus, &spi_bus_list, node)
    {
        if (bus->bus_id == bus_id)
        {
            found = bus;
            mk_ref_counter_inc(&found->ref);
            break;
        }
    }

    mk_mutex_unlock(&spi_bus_list_lock);
    return found;
}

mk_spi_bus_t *mk_spi_bus_find_by_name(const char *name)
{
    mk_spi_bus_t *bus;
    mk_spi_bus_t *found = NULL;

    if (!name)
    {
        return NULL;
    }

    mk_mutex_lock(&spi_bus_list_lock);

    mk_slist_foreach(bus, &spi_bus_list, node)
    {
        if (bus->name && strcmp(bus->name, name) == 0)
        {
            found = bus;
            mk_ref_counter_inc(&found->ref);
            break;
        }
    }

    mk_mutex_unlock(&spi_bus_list_lock);
    return found;
}

int mk_spi_bus_unregister(mk_spi_bus_t *bus)
{
    mk_spi_bus_t *iter;
    bool_t found = FALSE;

    if (!bus)
    {
        return -EINVAL;
    }

    mk_mutex_lock(&spi_bus_list_lock);

    /* 验证总线确实在全局链表中 */
    mk_slist_foreach(iter, &spi_bus_list, node)
    {
        if (iter == bus)
        {
            found = TRUE;
            break;
        }
    }

    if (!found)
    {
        mk_mutex_unlock(&spi_bus_list_lock);
        return -ENOENT;
    }

    /* 从全局链表移除 */
    mk_slist_del(&bus->node);

    mk_mutex_unlock(&spi_bus_list_lock);

    /* 注销内嵌 chardev */
    return mk_chardev_unregister(&bus->dev);
}

void mk_spi_bus_put(mk_spi_bus_t *bus)
{
    if (!bus)
    {
        return;
    }

    mk_ref_counter_dec(&bus->ref);
}

/* ================================================================
 * 传输参数校验
 * ================================================================ */

/**
 * @brief 校验传输参数
 *
 * 16 位数据模式下要求长度为偶数。
 */
static int spi_validate_transfer(mk_spi_bus_t *bus, const uint8_t *tx,
                                  uint8_t *rx, size_t len)
{
    if (!bus)
    {
        return -EINVAL;
    }

    if (len == 0)
    {
        return -EINVAL;
    }

    /* tx 和 rx 至少有一个有效 */
    if (!tx && !rx)
    {
        return -EINVAL;
    }

    /* 16 位数据模式下长度必须为偶数 */
    if (bus->config.data_size == 0x0800) /* SPI_DataSize_16b */
    {
        if (len & 1)
        {
            return -EINVAL;
        }
    }

    return 0;
}

/* ================================================================
 * 传输逻辑
 *
 * 使用 mk_mutex_trylock 进行传输互斥：
 * - mk_mutex_trylock 非阻塞，已被占用时返回 -EBUSY。
 * - 中断路径：mk_sem_wait 阻塞时自行恢复中断 → ISR 可达。
 * ================================================================ */

int mk_spi_transfer(mk_spi_bus_t *bus, const uint8_t *tx, uint8_t *rx,
                 size_t len, int flags)
{
    int ret;

    ret = spi_validate_transfer(bus, tx, rx, len);
    if (ret < 0)
    {
        return ret;
    }

    /* 获取传输锁：阻塞模式等待，非阻塞模式 trylock */
    if (flags & O_NONBLOCK)
    {
        if (mk_mutex_trylock(&bus->lock))
            return -EAGAIN;
    }
    else
    {
        mk_mutex_lock(&bus->lock);
    }

    bus->in_progress = TRUE;
    bus->cur_tx = tx;
    bus->cur_rx = rx;
    bus->cur_len = len;
    bus->cur_pos = 0;

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    if (bus->irq_mode)
    {
        /* 中断路径：启动传输 → 阻塞等待完成 */
        ret = bus->ops->transfer_start(bus);
        if (ret < 0)
        {
            bus->in_progress = FALSE;
            mk_mutex_unlock(&bus->lock);
            return ret;
        }

        if (flags & O_NONBLOCK)
        {
            bus->in_progress = FALSE;
            mk_mutex_unlock(&bus->lock);
            return -EAGAIN;
        }

        /*
         * 阻塞等待传输完成。
         * mk_sem_wait 在线程阻塞时会自行恢复中断 → ISR 可达，
         * 无需手动操作 cpulock。
         */
        ret = mk_sem_wait(&bus->transfer_done);
        if (ret < 0)
        {
            bus->in_progress = FALSE;
            mk_mutex_unlock(&bus->lock);
            return ret;
        }

        /* 传输完成 */
        ret = (int)bus->cur_pos;
        bus->in_progress = FALSE;
        mk_mutex_unlock(&bus->lock);

        return ret;
    }
#endif /* CONFIG_SPI_INTERRUPT */

    /* 轮询路径：直接执行，mutex 保证互斥 */
    (void)flags;
    ret = bus->ops->transfer_poll(bus, tx, rx, len);

    bus->in_progress = FALSE;
    mk_mutex_unlock(&bus->lock);

    return ret;
}

/* ================================================================
 * ISR 回调（仅 CONFIG_SPI_INTERRUPT 启用时编译）
 * ================================================================ */

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)

void mk_spi_core_isr_rx(mk_spi_bus_t *bus, uint8_t data)
{
    /* 若用户提供了 RX 缓冲区，写入当前传输位置 */
    if (bus->cur_rx && bus->cur_pos > 0 && bus->cur_pos <= bus->cur_len)
    {
        /* cur_pos 在 isr_tx 中已递增，指向下一个字节位置；
         * 接收数据应写入上一个已发送字节的对应位置 */
        bus->cur_rx[bus->cur_pos - 1] = data;
    }

    /* 同时存入 RX 消息队列（供 poll/read 使用） */
    mk_mq_send_from_isr(&bus->rx_mq, &data);
}

uint8_t mk_spi_core_isr_tx(mk_spi_bus_t *bus)
{
    uint8_t data;

    /* 获取当前待发送字节 */
    if (bus->cur_pos < bus->cur_len)
    {
        data = bus->cur_tx ? bus->cur_tx[bus->cur_pos] : 0xFF;
    }
    else
    {
        data = 0xFF; /* 不应到达此处 */
    }

    /* 推进位置 */
    bus->cur_pos++;

    /* 检查传输完成 */
    if (bus->cur_pos >= bus->cur_len)
    {
        uint8_t sig = 1;

        /* 发送 TX 完成信号 */
        mk_mq_send_from_isr(&bus->tx_done_mq, &sig);

        /* 唤醒等待线程 */
        mk_sem_post_from_isr(&bus->transfer_done);

        /* 若唤醒的线程优先级更高，触发 PendSV 上下文切换 */
        mk_thread_schedule_defer();
    }

    return data;
}

#endif /* CONFIG_SPI_INTERRUPT */

/* ================================================================
 * Chardev 操作接口
 * ================================================================ */

/**
 * @brief SPI chardev 打开操作
 *
 * 初始化硬件并应用当前配置。
 */
static int spi_chardev_open(void *priv, int flags)
{
    mk_spi_bus_t *bus = (mk_spi_bus_t *)priv;
    int ret;

    if (!bus || !bus->ops || !bus->ops->init)
    {
        return -EINVAL;
    }

    ret = bus->ops->init(bus);
    if (ret < 0)
    {
        return ret;
    }

    /* 应用当前保存的配置到硬件 */
    if (bus->ops->configure)
    {
        ret = bus->ops->configure(bus, &bus->config);
        if (ret < 0)
        {
            return ret;
        }
    }

    (void)flags;
    return 0;
}

/**
 * @brief SPI chardev 关闭操作
 *
 * chardev 框架层 open_count 保证仅在最后一次关闭时调用此函数。
 */
static int spi_chardev_close(void *priv)
{
    mk_spi_bus_t *bus = (mk_spi_bus_t *)priv;

    if (!bus || !bus->ops || !bus->ops->deinit)
    {
        return -EINVAL;
    }

    bus->ops->deinit(bus);
    return 0;
}

/**
 * @brief SPI chardev 写操作（纯发送）
 *
 * 调用 mk_spi_transfer 完成发送（rx=NULL，接收数据丢弃）。
 * 并发保护由 mk_spi_transfer 内部 in_progress 标志提供。
 */
static int spi_chardev_write(void *priv, const uint8_t *buf,
                              size_t len, int flags)
{
    mk_spi_bus_t *bus = (mk_spi_bus_t *)priv;
    return mk_spi_transfer(bus, buf, NULL, len, flags);
}

/**
 * @brief SPI chardev 读操作（纯接收）
 *
 * 调用 mk_spi_transfer 完成接收（tx=NULL，发送 0xFF 做时钟）。
 * 并发保护由 mk_spi_transfer 内部 in_progress 标志提供。
 */
static int spi_chardev_read(void *priv, uint8_t *buf, size_t len,
                             int flags)
{
    mk_spi_bus_t *bus = (mk_spi_bus_t *)priv;
    return mk_spi_transfer(bus, NULL, buf, len, flags);
}

/**
 * @brief SPI chardev ioctl 操作
 *
 * 配置修改通过 mk_mutex_trylock 防止与传输并发。
 * 传输由 mk_spi_transfer 内部管理互斥。
 */
static int spi_chardev_ioctl(void *priv, int cmd, void *arg)
{
    mk_spi_bus_t *bus = (mk_spi_bus_t *)priv;

    if (!bus) return -EINVAL;

    switch (cmd)
    {
    /* ---- 配置 ---- */
    case MK_SPI_IOC_SET_CONFIG:
    {
        const mk_spi_config_t *cfg;

        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, arg, sizeof(mk_spi_config_t)))
            return -EFAULT;
        cfg = (const mk_spi_config_t *)arg;

        if (cfg->mode != 0x0104) return -EINVAL; /* SPI_Mode_Master */

        if (mk_mutex_trylock(&bus->lock))
            return -EBUSY;

        if (bus->ops && bus->ops->configure)
        {
            int ret = bus->ops->configure(bus, cfg);
            if (ret < 0) { mk_mutex_unlock(&bus->lock); return ret; }
        }

        bus->config = *cfg;
        mk_mutex_unlock(&bus->lock);
        return 0;
    }

    case MK_SPI_IOC_GET_CONFIG:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(mk_spi_config_t)))
            return -EFAULT;
        *(mk_spi_config_t *)arg = bus->config;
        return 0;

    /* ---- 全双工传输 ---- */
    case MK_SPI_IOC_TRANSFER:
    {
        mk_spi_transfer_t *xfer;
        size_t len;

        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, arg, sizeof(mk_spi_transfer_t)))
            return -EFAULT;
        xfer = (mk_spi_transfer_t *)arg;
        if (!xfer->tx_buf && !xfer->rx_buf) return -EINVAL;

        /* 拷贝 len 到局部变量，防 TOCTOU */
        len = xfer->len;
        if (len == 0) return -EINVAL;

        if (xfer->tx_buf && mk_access_ok(VERIFY_READ, xfer->tx_buf, len))
            return -EFAULT;
        if (xfer->rx_buf && mk_access_ok(VERIFY_WRITE, xfer->rx_buf, len))
            return -EFAULT;

        return mk_spi_transfer(bus, xfer->tx_buf, xfer->rx_buf,
                            len, bus->dev.flags);
    }

    /* ---- 中断/轮询模式 ---- */
    case MK_SPI_IOC_SET_MODE:
    {
        int mode;

        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, arg, sizeof(int)))
            return -EFAULT;
        mode = *(const int *)arg;
        if (mode != 0 && mode != 1) return -EINVAL;

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
        if (mk_mutex_trylock(&bus->lock))
            return -EBUSY;

        if (bus->ops && bus->ops->set_mode)
        {
            int ret = bus->ops->set_mode(bus, mode);
            if (ret < 0) { mk_mutex_unlock(&bus->lock); return ret; }
        }

        bus->irq_mode = mode;
        mk_mutex_unlock(&bus->lock);
        return 0;
#else
        (void)mode;
        return -ENOSYS;
#endif
    }

    case MK_SPI_IOC_GET_MODE:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(int)))
            return -EFAULT;
        *(int *)arg = bus->irq_mode;
        return 0;

    /* ---- 总线状态 ---- */
    case MK_SPI_IOC_GET_BUS_INFO:
    {
        mk_spi_bus_info_t *info;

        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(mk_spi_bus_info_t)))
            return -EFAULT;
        info = (mk_spi_bus_info_t *)arg;
        info->is_busy = bus->in_progress;
        info->irq_enabled = bus->irq_mode;
#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
        info->rx_queue_count = (int)mk_mq_get_count(&bus->rx_mq);
        info->tx_queue_count = (int)mk_mq_get_count(&bus->tx_done_mq);
#else
        info->rx_queue_count = 0;
        info->tx_queue_count = 0;
#endif
        return 0;
    }

    /* ---- 速度 ---- */
    case MK_SPI_IOC_SET_SPEED:
    {
        mk_spi_config_t new_cfg;

        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, arg, sizeof(uint16_t)))
            return -EFAULT;

        if (mk_mutex_trylock(&bus->lock))
            return -EBUSY;

        new_cfg = bus->config;
        new_cfg.prescaler = *(const uint16_t *)arg;

        if (bus->ops && bus->ops->configure)
        {
            int ret = bus->ops->configure(bus, &new_cfg);
            if (ret < 0) { mk_mutex_unlock(&bus->lock); return ret; }
        }

        bus->config.prescaler = new_cfg.prescaler;
        mk_mutex_unlock(&bus->lock);
        return 0;
    }

    case MK_SPI_IOC_GET_SPEED:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(uint16_t)))
            return -EFAULT;
        *(uint16_t *)arg = bus->config.prescaler;
        return 0;

    default:
        return -ENOSYS;
    }
}

/**
 * @brief SPI chardev poll 操作
 *
 * 查询设备就绪状态：
 * - POLLOUT: 总线空闲时返回（可发送新传输）
 * - POLLIN:  RX 消息队列有数据时返回
 */
static int spi_chardev_poll(void *priv, int events)
{
    mk_spi_bus_t *bus = (mk_spi_bus_t *)priv;
    int revents = 0;

    if (!bus)
    {
        return POLLERR;
    }

    if (events & POLLOUT)
    {
        if (!bus->in_progress)
        {
            revents |= POLLOUT;
        }
    }

    if (events & POLLIN)
    {
#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
        if (mk_mq_get_count(&bus->rx_mq) > 0)
        {
            revents |= POLLIN;
        }
#else
        /* 轮询模式下无后台 RX：总线空闲即意味着上一次传输完成 */
        if (!bus->in_progress)
        {
            revents |= POLLIN;
        }
#endif
    }

    return revents;
}

/* ================================================================
 * 核心层初始化
 * ================================================================ */

/**
 * @brief SPI 核心层初始化
 *
 * 初始化 spi_bus_list_lock mutex。
 * 使用 MK_INIT_LOW_HARD(102) 确保在驱动 MK_INIT_HIGH_HAD(103) 调用
 * mk_spi_bus_register 之前完成初始化。
 */
static void spi_core_init(void)
{
    mk_mutex_init(&spi_bus_list_lock);
}

MK_INIT_LOW_HARD(spi_core_init);

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_spi_bus_register);
MK_EXPORT_SYMBOL(mk_spi_bus_find);
MK_EXPORT_SYMBOL(mk_spi_bus_unregister);
MK_EXPORT_SYMBOL(mk_spi_transfer);
