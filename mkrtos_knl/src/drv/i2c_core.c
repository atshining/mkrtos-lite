/**
 * @file i2c_core.c
 * @author ATShining (1358745329@qq.com)
 * @brief I2C 子系统核心实现 — 总线管理、传输状态机、chardev 集成
 * @version 0.1
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <i2c_core.h>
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
 * @brief 全局 I2C 总线链表（由 i2c_bus_list_lock 保护）
 */
static mk_slist_head_t i2c_bus_list = SLIST_HEAD_INIT(i2c_bus_list);

/**
 * @brief 全局 I2C 总线链表互斥锁
 */
static mk_mutex_t i2c_bus_list_lock;

/* ================================================================
 * Chardev 操作前向声明（定义见文件末尾）
 * ================================================================ */

static int  i2c_chardev_open(void *priv, int flags);
static int  i2c_chardev_close(void *priv);
static int  i2c_chardev_write(void *priv, const uint8_t *buf,
                               size_t len, int flags);
static int  i2c_chardev_read(void *priv, uint8_t *buf, size_t len,
                              int flags);
static int  i2c_chardev_ioctl(void *priv, int cmd, void *arg);
static int  i2c_chardev_poll(void *priv, int events);

/**
 * @brief I2C chardev 操作接口表（所有 I2C 总线共享）
 */
static const mk_chardev_ops_t i2c_chardev_ops = {
    .open  = i2c_chardev_open,
    .close = i2c_chardev_close,
    .write = i2c_chardev_write,
    .read  = i2c_chardev_read,
    .ioctl = i2c_chardev_ioctl,
    .poll  = i2c_chardev_poll,
};

/* ================================================================
 * 总线注册与查找
 * ================================================================ */

int mk_i2c_bus_register(mk_i2c_bus_t *bus)
{
    mk_i2c_bus_t *exist;
    int ret = 0;

    if (!bus || !bus->name || !bus->ops)
    {
        return -EINVAL;
    }

    mk_mutex_lock(&i2c_bus_list_lock);

    /* 检查重复 bus_id */
    mk_slist_foreach(exist, &i2c_bus_list, node)
    {
        if (exist->bus_id == bus->bus_id)
        {
            ret = -EEXIST;
            goto out;
        }
    }

    /* 检查重复名称 */
    mk_slist_foreach(exist, &i2c_bus_list, node)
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

#if IS_ENABLED(CONFIG_I2C_INTERRUPT)
    mk_sem_init(&bus->transfer_done, 0, 1);
#endif

    /* 设置并注册内嵌 chardev */
    bus->dev.name = bus->name;
    bus->dev.priv = bus;
    bus->dev.ops = &i2c_chardev_ops;
    bus->dev.flags = 0;
    ret = mk_chardev_register(&bus->dev);
    if (ret < 0)
    {
        goto out;
    }

    /* 加入全局列表 */
    INIT_SLIST_HEAD(&bus->node);
    mk_slist_add_append(&i2c_bus_list, &bus->node);

out:
    mk_mutex_unlock(&i2c_bus_list_lock);
    return ret;
}

mk_i2c_bus_t *mk_i2c_bus_find(int bus_id)
{
    mk_i2c_bus_t *bus;
    mk_i2c_bus_t *found = NULL;

    mk_mutex_lock(&i2c_bus_list_lock);

    mk_slist_foreach(bus, &i2c_bus_list, node)
    {
        if (bus->bus_id == bus_id)
        {
            found = bus;
            mk_ref_counter_inc(&found->ref);
            break;
        }
    }

    mk_mutex_unlock(&i2c_bus_list_lock);
    return found;
}

mk_i2c_bus_t *i2c_bus_find_by_name(const char *name)
{
    mk_i2c_bus_t *bus;
    mk_i2c_bus_t *found = NULL;

    if (!name)
    {
        return NULL;
    }

    mk_mutex_lock(&i2c_bus_list_lock);

    mk_slist_foreach(bus, &i2c_bus_list, node)
    {
        if (bus->name && strcmp(bus->name, name) == 0)
        {
            found = bus;
            mk_ref_counter_inc(&found->ref);
            break;
        }
    }

    mk_mutex_unlock(&i2c_bus_list_lock);
    return found;
}

int mk_i2c_bus_unregister(mk_i2c_bus_t *bus)
{
    mk_i2c_bus_t *iter;
    bool_t found = FALSE;

    if (!bus)
    {
        return -EINVAL;
    }

    mk_mutex_lock(&i2c_bus_list_lock);

    /* 验证总线确实在全局链表中 */
    mk_slist_foreach(iter, &i2c_bus_list, node)
    {
        if (iter == bus)
        {
            found = TRUE;
            break;
        }
    }

    if (!found)
    {
        mk_mutex_unlock(&i2c_bus_list_lock);
        return -ENOENT;
    }

    /* 从全局链表移除 */
    mk_slist_del(&bus->node);

    mk_mutex_unlock(&i2c_bus_list_lock);

    /* 注销内嵌 chardev */
    return mk_chardev_unregister(&bus->dev);
}

void mk_i2c_bus_put(mk_i2c_bus_t *bus)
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
 * 检查消息数组的有效性、地址范围、缓冲区完整性和 NOSTOP 标志使用。
 */
static int i2c_transfer_validate(mk_i2c_bus_t *bus, mk_i2c_msg_t *msgs, int num)
{
    int i;

    if (!bus)
    {
        return -EINVAL;
    }

    if (!msgs || num <= 0)
    {
        return -EINVAL;
    }

    for (i = 0; i < num; i++)
    {
        mk_i2c_msg_t *m = &msgs[i];

        /* 地址范围检查 */
        if (m->flags & I2C_M_TEN)
        {
            if (m->addr > 0x3FF)
            {
                return -EINVAL;
            }
        }
        else
        {
            if (m->addr > 0x7F)
            {
                return -EINVAL;
            }
        }

        /* 长度检查 */
        if (m->len == 0)
        {
            return -EINVAL;
        }

        /* 缓冲区检查 */
        if (!m->buf)
        {
            return -EINVAL;
        }

        /* NOSTOP 标志仅允许在非最后一条消息上使用 */
        if ((m->flags & I2C_M_NOSTOP) && (i == num - 1))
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

int mk_i2c_transfer(mk_i2c_bus_t *bus, mk_i2c_msg_t *msgs, int num, int flags)
{
    int ret;

    ret = i2c_transfer_validate(bus, msgs, num);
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
    bus->cur_msgs = msgs;
    bus->cur_num = num;
    bus->cur_msg_idx = 0;
    bus->cur_pos = 0;
    bus->cur_addr_phase = 0;
    bus->cur_10bit_read_restart = FALSE;

#if IS_ENABLED(CONFIG_I2C_INTERRUPT)
    if (bus->irq_mode)
    {
        /* 中断路径：启动传输 → 阻塞等待完成 */
        ret = bus->ops->master_xfer_start(bus);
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

        /* 传输完成，计算总字节数 */
        {
            int i;
            int total = 0;
            for (i = 0; i < num; i++)
            {
                total += msgs[i].len;
            }
            ret = total;
        }

        bus->in_progress = FALSE;
        mk_mutex_unlock(&bus->lock);

        return ret;
    }
#endif /* CONFIG_I2C_INTERRUPT */

    /* 轮询路径：直接执行，mutex 保证互斥 */
    (void)flags;
    ret = bus->ops->master_xfer_poll(bus, msgs, num);

    bus->in_progress = FALSE;
    mk_mutex_unlock(&bus->lock);

    return ret;
}

/* ================================================================
 * ISR 辅助函数（仅 CONFIG_I2C_INTERRUPT 启用时编译）
 * ================================================================ */

#if IS_ENABLED(CONFIG_I2C_INTERRUPT)

bool_t i2c_core_isr_needs_addr(mk_i2c_bus_t *bus)
{
    /* 10 位地址需要两个字节，phase < 2 表示地址尚未完全发送 */
    return (bus->cur_addr_phase < 2);
}

bool_t i2c_core_isr_is_read(mk_i2c_bus_t *bus)
{
    if (bus->cur_msg_idx >= bus->cur_num)
    {
        return FALSE;
    }
    return (bus->cur_msgs[bus->cur_msg_idx].flags & I2C_M_RD) ? TRUE : FALSE;
}

/**
 * @brief 获取当前阶段需要发送的字节
 *
 * 地址阶段（cur_addr_phase < 2）按两阶段处理：
 *   - phase 0 (首字节): 7bit: addr<<1|R/W; 10bit: 11110XX|W (写方向标头)
 *   - phase 1 (10bit 低字节): addr[7:0] (仅 10bit 模式进入此阶段)
 *
 * 地址发送完成后 (cur_addr_phase == 2)，进入数据阶段，
 * 从 msg->buf[cur_pos] 逐个发送。
 *
 * @note 10bit 读取的 REPEATED START+读标头由驱动 ISR 在地址发送完成后生成，
 *       不经过此函数。
 */
uint8_t mk_i2c_core_isr_get_tx_byte(mk_i2c_bus_t *bus)
{
    mk_i2c_msg_t *msg;

    if (bus->cur_msg_idx >= bus->cur_num)
    {
        return 0xFF; /* 不应到达此处 */
    }

    msg = &bus->cur_msgs[bus->cur_msg_idx];

    if (bus->cur_addr_phase < 2)
    {
        /* === 地址阶段 === */
        uint8_t addr_byte;

        if (bus->cur_addr_phase == 0)
        {
            /* 首个地址字节 */
            if (msg->flags & I2C_M_TEN)
            {
                /*
                 * 10 位地址首字节：11110 + addr[9:8] + W
                 * 即使是读取，首字节方向位也必须为写 (W=0)。
                 * 读取时驱动 ISR 在地址完成后发送 REPEATED START +
                 * 11110XX|R (标头+读方向)，由硬件自动完成。
                 */
                addr_byte = (uint8_t)(0xF0 | ((msg->addr >> 8) & 0x06));
            }
            else
            {
                /* 7 位地址：addr << 1 | R/W */
                addr_byte = (uint8_t)((msg->addr << 1) & 0xFE);
                if (msg->flags & I2C_M_RD)
                {
                    addr_byte |= 0x01;
                }
            }

            /* 推进地址阶段 */
            if (msg->flags & I2C_M_TEN)
            {
                bus->cur_addr_phase = 1; /* 还需发送低字节 */
            }
            else
            {
                bus->cur_addr_phase = 2; /* 7 位地址单字节已完成 */
            }

            return addr_byte;
        }
        else /* cur_addr_phase == 1 */
        {
            /* 10 位地址第二字节：addr[7:0] */
            addr_byte = (uint8_t)(msg->addr & 0xFF);
            bus->cur_addr_phase = 2; /* 10 位地址两字节均已完成 */
            return addr_byte;
        }
    }
    else
    {
        /* === 数据阶段 === */
        uint8_t data;
        if (bus->cur_pos < msg->len)
        {
            data = msg->buf[bus->cur_pos];
            bus->cur_pos++;
        }
        else
        {
            data = 0xFF; /* 不应到达此处 */
        }
        return data;
    }
}

void i2c_core_isr_put_rx_byte(mk_i2c_bus_t *bus, uint8_t byte)
{
    mk_i2c_msg_t *msg;

    if (bus->cur_msg_idx >= bus->cur_num)
    {
        return; /* 不应到达此处 */
    }

    msg = &bus->cur_msgs[bus->cur_msg_idx];

    if (bus->cur_pos < msg->len)
    {
        msg->buf[bus->cur_pos] = byte;
        bus->cur_pos++;
    }
}

bool_t i2c_core_isr_is_last_byte(mk_i2c_bus_t *bus)
{
    mk_i2c_msg_t *msg;

    if (bus->cur_msg_idx >= bus->cur_num)
    {
        return TRUE;
    }

    msg = &bus->cur_msgs[bus->cur_msg_idx];
    return (bus->cur_pos >= msg->len) ? TRUE : FALSE;
}

bool_t i2c_core_isr_is_msg_done(mk_i2c_bus_t *bus)
{
    return (bus->cur_msg_idx >= bus->cur_num) ? TRUE : FALSE;
}

void i2c_core_isr_advance_msg(mk_i2c_bus_t *bus)
{
    bus->cur_msg_idx++;
    bus->cur_pos = 0;
    bus->cur_addr_phase = 0;
}

void i2c_core_isr_transfer_done(mk_i2c_bus_t *bus)
{
    bus->in_progress = FALSE;
    mk_sem_post_from_isr(&bus->transfer_done);
    mk_thread_schedule_defer();
}

void i2c_core_isr_transfer_error(mk_i2c_bus_t *bus)
{
    bus->in_progress = FALSE;
    mk_sem_post_from_isr(&bus->transfer_done);
    mk_thread_schedule_defer();
}

#endif /* CONFIG_I2C_INTERRUPT */

/* ================================================================
 * Chardev 操作接口
 * ================================================================ */

/**
 * @brief I2C chardev 打开操作
 *
 * 初始化硬件并应用当前配置。
 */
static int i2c_chardev_open(void *priv, int flags)
{
    mk_i2c_bus_t *bus = (mk_i2c_bus_t *)priv;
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
 * @brief I2C chardev 关闭操作
 *
 * chardev 框架层 open_count 保证仅在最后一次关闭时调用此函数。
 */
static int i2c_chardev_close(void *priv)
{
    mk_i2c_bus_t *bus = (mk_i2c_bus_t *)priv;

    if (!bus || !bus->ops || !bus->ops->deinit)
    {
        return -EINVAL;
    }

    bus->ops->deinit(bus);
    return 0;
}

/**
 * @brief I2C chardev 写操作 — 不支持
 *
 * I2C 传输需要指定从机地址，不能通过单纯的 write/read 完成。
 * 所有 I2C 通信必须使用 MK_I2C_IOC_TRANSFER ioctl。
 * 此设计与 Linux i2c-dev 一致。
 */
static int i2c_chardev_write(void *priv, const uint8_t *buf,
                              size_t len, int flags)
{
    (void)priv;
    (void)buf;
    (void)len;
    (void)flags;
    return -ENOSYS;
}

/**
 * @brief I2C chardev 读操作 — 不支持
 *
 * 见 write 操作注释。
 */
static int i2c_chardev_read(void *priv, uint8_t *buf, size_t len,
                             int flags)
{
    (void)priv;
    (void)buf;
    (void)len;
    (void)flags;
    return -ENOSYS;
}

/**
 * @brief I2C chardev ioctl 操作
 *
 * 配置修改（SET_CONFIG/SET_MODE）通过 mk_mutex_trylock 防止与传输并发。
 * 传输（TRANSFER）由 mk_i2c_transfer 内部管理互斥。
 */
static int i2c_chardev_ioctl(void *priv, int cmd, void *arg)
{
    mk_i2c_bus_t *bus = (mk_i2c_bus_t *)priv;

    if (!bus)
    {
        return -EINVAL;
    }

    switch (cmd)
    {
    /* ---- 配置 ---- */
    case MK_I2C_IOC_SET_CONFIG:
    {
        const mk_i2c_config_t *cfg;
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, arg, sizeof(mk_i2c_config_t)))
            return -EFAULT;
        cfg = (const mk_i2c_config_t *)arg;

        if (cfg->speed != I2C_SPEED_STANDARD &&
            cfg->speed != I2C_SPEED_FAST)
            return -EINVAL;
        if (cfg->addressing != I2C_ADDRESSING_7BIT &&
            cfg->addressing != I2C_ADDRESSING_10BIT)
            return -EINVAL;

        /* 尝试获取锁 — 传输中时返回 -EBUSY */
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

    case MK_I2C_IOC_GET_CONFIG:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(mk_i2c_config_t)))
            return -EFAULT;
        *(mk_i2c_config_t *)arg = bus->config;
        return 0;

    /* ---- 消息传输 ---- */
    case MK_I2C_IOC_TRANSFER:
    {
        mk_i2c_transfer_t *xfer;
        int i, num;

        if (mk_access_ok(VERIFY_READ, arg, sizeof(mk_i2c_transfer_t)))
            return -EFAULT;
        xfer = (mk_i2c_transfer_t *)arg;

        /* 拷贝 num 到局部变量，防 TOCTOU */
        num = xfer->num;
        if (!xfer->msgs || num <= 0) return -EINVAL;
        if ((size_t)num > (size_t)(-1) / sizeof(mk_i2c_msg_t))
            return -EINVAL;

        if (mk_access_ok(VERIFY_READ, xfer->msgs,
            (size_t)num * sizeof(mk_i2c_msg_t)))
            return -EFAULT;

        for (i = 0; i < num; i++)
        {
            if (!xfer->msgs[i].buf || xfer->msgs[i].len == 0)
                return -EINVAL;
            if (xfer->msgs[i].flags & I2C_M_RD)
            {
                if (mk_access_ok(VERIFY_WRITE, xfer->msgs[i].buf,
                    xfer->msgs[i].len))
                    return -EFAULT;
            }
            else
            {
                if (mk_access_ok(VERIFY_READ, xfer->msgs[i].buf,
                    xfer->msgs[i].len))
                    return -EFAULT;
            }
        }

        return mk_i2c_transfer(bus, xfer->msgs, num, bus->dev.flags);
    }

    /* ---- 中断/轮询模式 ---- */
    case MK_I2C_IOC_SET_MODE:
    {
        int mode;
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, arg, sizeof(int)))
            return -EFAULT;
        mode = *(const int *)arg;
        if (mode != 0 && mode != 1) return -EINVAL;

#if IS_ENABLED(CONFIG_I2C_INTERRUPT)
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

    case MK_I2C_IOC_GET_MODE:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(int)))
            return -EFAULT;
        *(int *)arg = bus->irq_mode;
        return 0;

    /* ---- 总线状态 ---- */
    case MK_I2C_IOC_GET_BUS_INFO:
    {
        mk_i2c_bus_info_t *info;
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(mk_i2c_bus_info_t)))
            return -EFAULT;
        info = (mk_i2c_bus_info_t *)arg;
        info->is_busy = bus->in_progress;
        info->irq_enabled = bus->irq_mode;
        return 0;
    }

    default:
        return -ENOSYS;
    }
}

/**
 * @brief I2C chardev poll 操作
 *
 * 查询设备就绪状态：
 * - POLLOUT: 总线空闲时返回（可发起新传输）
 * - POLLIN:  总线空闲时返回（上次传输已完成，可读取结果）
 */
static int i2c_chardev_poll(void *priv, int events)
{
    mk_i2c_bus_t *bus = (mk_i2c_bus_t *)priv;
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
        /* 总线空闲即意味着上次传输已完成 */
        if (!bus->in_progress)
        {
            revents |= POLLIN;
        }
    }

    return revents;
}

/* ================================================================
 * 核心层初始化
 * ================================================================ */

/**
 * @brief I2C 核心层初始化
 *
 * 初始化 i2c_bus_list_lock mutex。
 * 使用 MK_INIT_LOW_HARD(102) 确保在驱动 MK_INIT_HIGH_HAD(103) 调用
 * mk_i2c_bus_register 之前完成初始化。
 */
static void i2c_core_init(void)
{
    mk_mutex_init(&i2c_bus_list_lock);
}

MK_INIT_LOW_HARD(i2c_core_init);

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_i2c_bus_register);
MK_EXPORT_SYMBOL(mk_i2c_bus_find);
MK_EXPORT_SYMBOL(mk_i2c_bus_unregister);
MK_EXPORT_SYMBOL(mk_i2c_transfer);
