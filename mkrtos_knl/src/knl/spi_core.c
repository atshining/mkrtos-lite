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
#include <fcntl.h>
#include <err.h>
#include <poll.h>
#include <string.h>
#include <thread.h>
#include <util.h>
#include <auto_call.h>

/**
 * @brief 全局 SPI 总线链表
 */
static slist_head_t spi_bus_list = SLIST_HEAD_INIT(spi_bus_list);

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
static const chardev_ops_t spi_chardev_ops = {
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

int spi_bus_register(spi_bus_t *bus)
{
    spi_bus_t *exist;

    if (!bus || !bus->name || !bus->ops)
    {
        return -EINVAL;
    }

    /* 检查重复 bus_id */
    slist_foreach(exist, &spi_bus_list, node)
    {
        if (exist->bus_id == bus->bus_id)
        {
            return -EEXIST;
        }
    }

    /* 检查重复名称 */
    slist_foreach(exist, &spi_bus_list, node)
    {
        if (exist->name && bus->name &&
            strcmp(exist->name, bus->name) == 0)
        {
            return -EEXIST;
        }
    }

    /* 初始化 mutex */
    mutex_init(&bus->lock);
    bus->in_progress = FALSE;
    bus->irq_mode = 0; /* 默认轮询模式 */

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    sem_init(&bus->transfer_done, 0, 1);
#endif

    /* 设置并注册内嵌 chardev */
    bus->dev.name = bus->name;
    bus->dev.priv = bus;
    bus->dev.ops = &spi_chardev_ops;
    bus->dev.flags = 0;
    chardev_register(&bus->dev);

    /* 加入全局列表 */
    INIT_SLIST_HEAD(&bus->node);
    slist_add_append(&spi_bus_list, &bus->node);

    return 0;
}

spi_bus_t *spi_bus_find(int bus_id)
{
    spi_bus_t *bus;

    slist_foreach(bus, &spi_bus_list, node)
    {
        if (bus->bus_id == bus_id)
        {
            return bus;
        }
    }

    return NULL;
}

spi_bus_t *spi_bus_find_by_name(const char *name)
{
    spi_bus_t *bus;

    if (!name)
    {
        return NULL;
    }

    slist_foreach(bus, &spi_bus_list, node)
    {
        if (bus->name && strcmp(bus->name, name) == 0)
        {
            return bus;
        }
    }

    return NULL;
}

/* ================================================================
 * 传输参数校验
 * ================================================================ */

/**
 * @brief 校验传输参数
 *
 * 16 位数据模式下要求长度为偶数。
 */
static int spi_validate_transfer(spi_bus_t *bus, const uint8_t *tx,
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
 * 使用 mutex_trylock 进行传输互斥：
 * - mutex_trylock 非阻塞，已被占用时返回 -EBUSY。
 * - 中断路径：sem_wait 阻塞时自行恢复中断 → ISR 可达。
 * ================================================================ */

int spi_transfer(spi_bus_t *bus, const uint8_t *tx, uint8_t *rx,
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
        if (mutex_trylock(&bus->lock))
            return -EAGAIN;
    }
    else
    {
        mutex_lock(&bus->lock);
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
            mutex_unlock(&bus->lock);
            return ret;
        }

        if (flags & O_NONBLOCK)
        {
            bus->in_progress = FALSE;
            mutex_unlock(&bus->lock);
            return -EAGAIN;
        }

        /*
         * 阻塞等待传输完成。
         * sem_wait 在线程阻塞时会自行恢复中断 → ISR 可达，
         * 无需手动操作 cpulock。
         */
        ret = sem_wait(&bus->transfer_done);
        if (ret < 0)
        {
            bus->in_progress = FALSE;
            mutex_unlock(&bus->lock);
            return ret;
        }

        /* 传输完成 */
        ret = (int)bus->cur_pos;
        bus->in_progress = FALSE;
        mutex_unlock(&bus->lock);

        return ret;
    }
#endif /* CONFIG_SPI_INTERRUPT */

    /* 轮询路径：直接执行，mutex 保证互斥 */
    (void)flags;
    ret = bus->ops->transfer_poll(bus, tx, rx, len);

    bus->in_progress = FALSE;
    mutex_unlock(&bus->lock);

    return ret;
}

/* ================================================================
 * ISR 回调（仅 CONFIG_SPI_INTERRUPT 启用时编译）
 * ================================================================ */

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)

void spi_core_isr_rx(spi_bus_t *bus, uint8_t data)
{
    /* 若用户提供了 RX 缓冲区，写入当前传输位置 */
    if (bus->cur_rx && bus->cur_pos > 0 && bus->cur_pos <= bus->cur_len)
    {
        /* cur_pos 在 isr_tx 中已递增，指向下一个字节位置；
         * 接收数据应写入上一个已发送字节的对应位置 */
        bus->cur_rx[bus->cur_pos - 1] = data;
    }

    /* 同时存入 RX 消息队列（供 poll/read 使用） */
    mq_send_from_isr(&bus->rx_mq, &data);
}

uint8_t spi_core_isr_tx(spi_bus_t *bus)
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
        mq_send_from_isr(&bus->tx_done_mq, &sig);

        /* 唤醒等待线程 */
        sem_post_from_isr(&bus->transfer_done);

        /* 若唤醒的线程优先级更高，触发 PendSV 上下文切换 */
        thread_schedule_defer();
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
    spi_bus_t *bus = (spi_bus_t *)priv;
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
 */
static int spi_chardev_close(void *priv)
{
    spi_bus_t *bus = (spi_bus_t *)priv;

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
 * 调用 spi_transfer 完成发送（rx=NULL，接收数据丢弃）。
 * 并发保护由 spi_transfer 内部 in_progress 标志提供。
 */
static int spi_chardev_write(void *priv, const uint8_t *buf,
                              size_t len, int flags)
{
    spi_bus_t *bus = (spi_bus_t *)priv;
    return spi_transfer(bus, buf, NULL, len, flags);
}

/**
 * @brief SPI chardev 读操作（纯接收）
 *
 * 调用 spi_transfer 完成接收（tx=NULL，发送 0xFF 做时钟）。
 * 并发保护由 spi_transfer 内部 in_progress 标志提供。
 */
static int spi_chardev_read(void *priv, uint8_t *buf, size_t len,
                             int flags)
{
    spi_bus_t *bus = (spi_bus_t *)priv;
    return spi_transfer(bus, NULL, buf, len, flags);
}

/**
 * @brief SPI chardev ioctl 操作
 *
 * 配置修改通过 mutex_trylock 防止与传输并发。
 * 传输由 spi_transfer 内部管理互斥。
 */
static int spi_chardev_ioctl(void *priv, int cmd, void *arg)
{
    spi_bus_t *bus = (spi_bus_t *)priv;

    if (!bus) return -EINVAL;

    switch (cmd)
    {
    /* ---- 配置 ---- */
    case SPI_IOC_SET_CONFIG:
    {
        const spi_config_t *cfg;

        if (!arg) return -EINVAL;
        cfg = (const spi_config_t *)arg;

        if (cfg->mode != 0x0104) return -EINVAL; /* SPI_Mode_Master */

        if (mutex_trylock(&bus->lock))
            return -EBUSY;

        if (bus->ops && bus->ops->configure)
        {
            int ret = bus->ops->configure(bus, cfg);
            if (ret < 0) { mutex_unlock(&bus->lock); return ret; }
        }

        bus->config = *cfg;
        mutex_unlock(&bus->lock);
        return 0;
    }

    case SPI_IOC_GET_CONFIG:
        if (!arg) return -EINVAL;
        *(spi_config_t *)arg = bus->config;
        return 0;

    /* ---- 全双工传输 ---- */
    case SPI_IOC_TRANSFER:
    {
        spi_transfer_t *xfer;

        if (!arg) return -EINVAL;
        xfer = (spi_transfer_t *)arg;
        if (!xfer->tx_buf && !xfer->rx_buf) return -EINVAL;
        if (xfer->len == 0) return -EINVAL;

        return spi_transfer(bus, xfer->tx_buf, xfer->rx_buf,
                            xfer->len, bus->dev.flags);
    }

    /* ---- 中断/轮询模式 ---- */
    case SPI_IOC_SET_MODE:
    {
        int mode;

        if (!arg) return -EINVAL;
        mode = *(const int *)arg;
        if (mode != 0 && mode != 1) return -EINVAL;

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
        if (mutex_trylock(&bus->lock))
            return -EBUSY;

        if (bus->ops && bus->ops->set_mode)
        {
            int ret = bus->ops->set_mode(bus, mode);
            if (ret < 0) { mutex_unlock(&bus->lock); return ret; }
        }

        bus->irq_mode = mode;
        mutex_unlock(&bus->lock);
        return 0;
#else
        (void)mode;
        return -ENOSYS;
#endif
    }

    case SPI_IOC_GET_MODE:
        if (!arg) return -EINVAL;
        *(int *)arg = bus->irq_mode;
        return 0;

    /* ---- 总线状态 ---- */
    case SPI_IOC_GET_BUS_INFO:
    {
        spi_bus_info_t *info;

        if (!arg) return -EINVAL;
        info = (spi_bus_info_t *)arg;
        info->is_busy = bus->in_progress;
        info->irq_enabled = bus->irq_mode;
#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
        info->rx_queue_count = (int)mq_get_count(&bus->rx_mq);
        info->tx_queue_count = (int)mq_get_count(&bus->tx_done_mq);
#else
        info->rx_queue_count = 0;
        info->tx_queue_count = 0;
#endif
        return 0;
    }

    /* ---- 速度 ---- */
    case SPI_IOC_SET_SPEED:
    {
        spi_config_t new_cfg;

        if (!arg) return -EINVAL;

        if (mutex_trylock(&bus->lock))
            return -EBUSY;

        new_cfg = bus->config;
        new_cfg.prescaler = *(const uint16_t *)arg;

        if (bus->ops && bus->ops->configure)
        {
            int ret = bus->ops->configure(bus, &new_cfg);
            if (ret < 0) { mutex_unlock(&bus->lock); return ret; }
        }

        bus->config.prescaler = new_cfg.prescaler;
        mutex_unlock(&bus->lock);
        return 0;
    }

    case SPI_IOC_GET_SPEED:
        if (!arg) return -EINVAL;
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
    spi_bus_t *bus = (spi_bus_t *)priv;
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
        if (mq_get_count(&bus->rx_mq) > 0)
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
 * 总线由各驱动通过 INIT_HIGH_HAD（103）调用 spi_bus_register 注册，
 * spi_bus_register 内部已完成 chardev 注册。核心层无需额外初始化。
 */
static void spi_core_init(void)
{
    /* 所有初始化已在 spi_bus_register 中完成 */
}

INIT_ONBOOT(spi_core_init);
