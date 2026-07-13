/**
 * @file gpio_core.c
 * @author ATShining (1358745329@qq.com)
 * @brief GPIO 子系统核心实现 — 芯片管理、chardev 集成、中断、快速模式
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <gpio_core.h>
#include <atomics.h>
#include <fcntl.h>
#include <err.h>
#include <poll.h>
#include <string.h>
#include <thread.h>
#include <auto_call.h>
#include <mutex.h>
#include <uaccess.h>

/**
 * @brief 全局 GPIO 芯片链表
 *
 * 写操作仅在初始化阶段发生（mk_gpio_chip_register），
 * 读操作在运行时发生（mk_gpio_chip_find*）。由 gpio_chip_list_lock 保护。
 */
static mk_slist_head_t gpio_chip_list = SLIST_HEAD_INIT(gpio_chip_list);

/**
 * @brief 全局 GPIO 芯片链表互斥锁
 */
static mk_mutex_t gpio_chip_list_lock;

/* ================================================================
 * Chardev 操作前向声明（定义见文件末尾）
 * ================================================================ */

static int  gpio_chardev_open(void *priv, int flags);
static int  gpio_chardev_close(void *priv);
static int  gpio_chardev_write(void *priv, const uint8_t *buf,
                                size_t len, int flags);
static int  gpio_chardev_read(void *priv, uint8_t *buf, size_t len,
                               int flags);
static int  gpio_chardev_ioctl(void *priv, int cmd, void *arg);
static int  gpio_chardev_poll(void *priv, int events);

/**
 * @brief GPIO chardev 操作接口表（所有 GPIO 芯片共享）
 */
static const mk_chardev_ops_t gpio_chardev_ops = {
    .open  = gpio_chardev_open,
    .close = gpio_chardev_close,
    .write = gpio_chardev_write,
    .read  = gpio_chardev_read,
    .ioctl = gpio_chardev_ioctl,
    .poll  = gpio_chardev_poll,
};

/* ================================================================
 * 默认引脚配置
 * ================================================================ */

/** 所有引脚默认配置：输入、推挽、2MHz、浮空、AF0 */
static const mk_gpio_pin_config_t gpio_default_pin_cfg = {
    .pin   = 0,
    .mode  = 0x00, /* GPIO_Mode_IN */
    .otype = 0x00, /* GPIO_OType_PP */
    .speed = 0x00, /* GPIO_Speed_2MHz */
    .pupd  = 0x00, /* GPIO_PuPd_NOPULL */
    .af    = 0,
};

/* ================================================================
 * 芯片注册与查找
 * ================================================================ */

int mk_gpio_chip_register(mk_gpio_chip_t *chip)
{
    mk_gpio_chip_t *exist;
    int ret = 0;
    int i;

    if (!chip || !chip->name || !chip->ops)
    {
        return -EINVAL;
    }

    mk_mutex_lock(&gpio_chip_list_lock);

    /* 检查重复 chip_id */
    mk_slist_foreach(exist, &gpio_chip_list, node)
    {
        if (exist->chip_id == chip->chip_id)
        {
            ret = -EEXIST;
            goto out;
        }
    }

    /* 检查重复名称 */
    mk_slist_foreach(exist, &gpio_chip_list, node)
    {
        if (exist->name && chip->name &&
            strcmp(exist->name, chip->name) == 0)
        {
            ret = -EEXIST;
            goto out;
        }
    }

    /* 初始化同步对象 */
    mk_spinlock_init(&chip->lock);
    mk_ref_counter_init(&chip->ref);
    chip->flags = 0;          /* 默认非快速模式 */
    chip->intr_pending = 0;   /* 无待处理中断 */

    /* 初始化 pin_cfgs 为默认值 */
    for (i = 0; i < GPIO_PINS_PER_CHIP; i++)
    {
        chip->pin_cfgs[i] = gpio_default_pin_cfg;
        chip->pin_cfgs[i].pin = (uint16_t)i;
    }

    /* 设置并注册内嵌 chardev */
    chip->dev.name = chip->name;
    chip->dev.priv = chip;
    chip->dev.ops = &gpio_chardev_ops;
    chip->dev.flags = 0;
    ret = mk_chardev_register(&chip->dev);
    if (ret < 0)
    {
        goto out;
    }

    /* 加入全局列表 */
    INIT_SLIST_HEAD(&chip->node);
    mk_slist_add_append(&gpio_chip_list, &chip->node);

out:
    mk_mutex_unlock(&gpio_chip_list_lock);
    return ret;
}

mk_gpio_chip_t *mk_gpio_chip_find(int chip_id)
{
    mk_gpio_chip_t *chip;
    mk_gpio_chip_t *found = NULL;

    mk_mutex_lock(&gpio_chip_list_lock);

    mk_slist_foreach(chip, &gpio_chip_list, node)
    {
        if (chip->chip_id == (uint8_t)chip_id)
        {
            found = chip;
            mk_ref_counter_inc(&found->ref);
            break;
        }
    }

    mk_mutex_unlock(&gpio_chip_list_lock);
    return found;
}

mk_gpio_chip_t *gpio_chip_find_by_name(const char *name)
{
    mk_gpio_chip_t *chip;
    mk_gpio_chip_t *found = NULL;

    if (!name)
    {
        return NULL;
    }

    mk_mutex_lock(&gpio_chip_list_lock);

    mk_slist_foreach(chip, &gpio_chip_list, node)
    {
        if (chip->name && strcmp(chip->name, name) == 0)
        {
            found = chip;
            mk_ref_counter_inc(&found->ref);
            break;
        }
    }

    mk_mutex_unlock(&gpio_chip_list_lock);
    return found;
}

int mk_gpio_chip_unregister(mk_gpio_chip_t *chip)
{
    mk_gpio_chip_t *iter;
    bool_t found = FALSE;

    if (!chip)
    {
        return -EINVAL;
    }

    mk_mutex_lock(&gpio_chip_list_lock);

    /* 验证芯片确实在全局链表中 */
    mk_slist_foreach(iter, &gpio_chip_list, node)
    {
        if (iter == chip)
        {
            found = TRUE;
            break;
        }
    }

    if (!found)
    {
        mk_mutex_unlock(&gpio_chip_list_lock);
        return -ENOENT;
    }

    /* 从全局链表移除 */
    mk_slist_del(&chip->node);

    mk_mutex_unlock(&gpio_chip_list_lock);

    /* 注销内嵌 chardev */
    return mk_chardev_unregister(&chip->dev);
}

void mk_gpio_chip_put(mk_gpio_chip_t *chip)
{
    if (!chip)
    {
        return;
    }

    mk_ref_counter_dec(&chip->ref);
}

/* ================================================================
 * 中断通知（ISR 安全）
 * ================================================================ */

bool_t mk_gpio_chip_intr_notify(mk_gpio_chip_t *chip, uint8_t pin)
{
    mword_t s;
    bool_t ret;

    if (!chip || pin >= GPIO_PINS_PER_CHIP)
    {
        return FALSE;
    }

    /* ISR 与线程并发保护 intr_pending */
    s = mk_spinlock_lock(&chip->lock);
    chip->intr_pending |= GPIO_PIN_MASK(pin);
    mk_spinlock_set(&chip->lock, s);

    /*
     * mk_chardev_poll_notify 在锁外调用：
     * spinlock 仅保护 intr_pending 位操作，
     * mk_chardev_poll_notify 本身是 ISR 安全的。
     */
    ret = mk_chardev_poll_notify(&chip->dev);

    return ret;
}

/* ================================================================
 * ioctl 子函数
 * ================================================================ */

/**
 * @brief 校验引脚配置参数合法性
 *
 * 检查字段组合的合理性：
 *  - 模拟模式下上/下拉无意义（但仍接受用户值）
 *  - AF 模式下 af 编号范围
 */
static int gpio_validate_pin_config(const mk_gpio_pin_config_t *cfg)
{
    if (!cfg)
    {
        return -EINVAL;
    }

    if (cfg->pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    /* 模式值域检查：仅 0-3 合法 (IN/OUT/AF/AN) */
    if (cfg->mode > 3)
    {
        return -EINVAL;
    }

    /* AF 模式需有效 af 编号 */
    if (cfg->mode == 0x02 && cfg->af > 15) /* GPIO_Mode_AF */
    {
        return -EINVAL;
    }

    return 0;
}

/**
 * @brief 处理 MK_GPIO_IOC_SET_PIN_CONFIG
 */
static int gpio_ioctl_set_pin_config(mk_gpio_chip_t *chip, void *arg)
{
    const mk_gpio_pin_config_t *cfg;
    int ret;

    if (!arg) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, arg, sizeof(mk_gpio_pin_config_t)))
        return -EFAULT;

    cfg = (const mk_gpio_pin_config_t *)arg;

    ret = gpio_validate_pin_config(cfg);
    if (ret < 0)
    {
        return ret;
    }

    if (chip->ops && chip->ops->configure_pin)
    {
        ret = chip->ops->configure_pin(chip, cfg);
        if (ret < 0)
        {
            return ret;
        }
    }

    /* 更新缓存 */
    chip->pin_cfgs[cfg->pin] = *cfg;

    return 0;
}

/**
 * @brief 处理 MK_GPIO_IOC_GET_PIN_CONFIG
 */
static int gpio_ioctl_get_pin_config(mk_gpio_chip_t *chip, void *arg)
{
    mk_gpio_pin_config_t *cfg;

    if (!arg) return -EINVAL;
    /* VERIFY_WRITE 隐含可读 */
    if (mk_access_ok(VERIFY_WRITE, arg, sizeof(mk_gpio_pin_config_t)))
        return -EFAULT;

    cfg = (mk_gpio_pin_config_t *)arg;

    if (cfg->pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    /* 从缓存读取 */
    *cfg = chip->pin_cfgs[cfg->pin];

    return 0;
}

/**
 * @brief 处理 MK_GPIO_IOC_WRITE_PIN
 */
static int gpio_ioctl_write_pin(mk_gpio_chip_t *chip, void *arg)
{
    const mk_gpio_pin_value_t *pv;

    if (!arg) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, arg, sizeof(mk_gpio_pin_value_t)))
        return -EFAULT;

    pv = (const mk_gpio_pin_value_t *)arg;

    if (pv->pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    if (!chip->ops || !chip->ops->write_pin)
    {
        return -ENOSYS;
    }

    return chip->ops->write_pin(chip, pv->pin, pv->value);
}

/**
 * @brief 处理 MK_GPIO_IOC_READ_PIN
 */
static int gpio_ioctl_read_pin(mk_gpio_chip_t *chip, void *arg)
{
    mk_gpio_pin_value_t *pv;
    uint8_t read_val;
    int ret;

    if (!arg) return -EINVAL;
    /* VERIFY_WRITE 隐含可读 */
    if (mk_access_ok(VERIFY_WRITE, arg, sizeof(mk_gpio_pin_value_t)))
        return -EFAULT;

    pv = (mk_gpio_pin_value_t *)arg;

    if (pv->pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    if (!chip->ops || !chip->ops->read_pin)
    {
        return -ENOSYS;
    }

    ret = chip->ops->read_pin(chip, pv->pin, &read_val);
    if (ret < 0)
    {
        return ret;
    }

    pv->value = read_val;
    return 0;
}

/**
 * @brief 处理 MK_GPIO_IOC_TOGGLE_PIN
 */
static int gpio_ioctl_toggle_pin(mk_gpio_chip_t *chip, void *arg)
{
    const uint8_t *pin;

    if (!arg) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, arg, sizeof(uint8_t)))
        return -EFAULT;

    pin = (const uint8_t *)arg;

    if (*pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    if (!chip->ops || !chip->ops->toggle_pin)
    {
        return -ENOSYS;
    }

    return chip->ops->toggle_pin(chip, *pin);
}

/**
 * @brief 处理 MK_GPIO_IOC_WRITE_PORT
 */
static int gpio_ioctl_write_port(mk_gpio_chip_t *chip, void *arg)
{
    const mk_gpio_port_value_t *pv;

    if (!arg) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, arg, sizeof(mk_gpio_port_value_t)))
        return -EFAULT;

    pv = (const mk_gpio_port_value_t *)arg;

    if (!chip->ops || !chip->ops->write_port)
    {
        return -ENOSYS;
    }

    return chip->ops->write_port(chip, pv->value);
}

/**
 * @brief 处理 MK_GPIO_IOC_READ_PORT
 */
static int gpio_ioctl_read_port(mk_gpio_chip_t *chip, void *arg)
{
    mk_gpio_port_value_t *pv;
    uint16_t val;
    int ret;

    if (!arg) return -EINVAL;
    if (mk_access_ok(VERIFY_WRITE, arg, sizeof(mk_gpio_port_value_t)))
        return -EFAULT;

    pv = (mk_gpio_port_value_t *)arg;

    if (!chip->ops || !chip->ops->read_port)
    {
        return -ENOSYS;
    }

    ret = chip->ops->read_port(chip, &val);
    if (ret < 0)
    {
        return ret;
    }

    pv->value = val;
    return 0;
}

/**
 * @brief 处理 MK_GPIO_IOC_INTR_ENABLE
 */
static int gpio_ioctl_intr_enable(mk_gpio_chip_t *chip, void *arg)
{
    const mk_gpio_intr_config_t *icfg;

    if (!arg) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, arg, sizeof(mk_gpio_intr_config_t)))
        return -EFAULT;

    icfg = (const mk_gpio_intr_config_t *)arg;

    if (icfg->pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    if (icfg->trigger > GPIO_INTR_TRIG_BOTH)
    {
        return -EINVAL;
    }

    if (!chip->ops || !chip->ops->intr_enable)
    {
        return -ENOSYS;
    }

    return chip->ops->intr_enable(chip, icfg->pin, icfg->trigger);
}

/**
 * @brief 处理 MK_GPIO_IOC_INTR_DISABLE
 */
static int gpio_ioctl_intr_disable(mk_gpio_chip_t *chip, void *arg)
{
    const uint8_t *pin;

    if (!arg) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, arg, sizeof(uint8_t)))
        return -EFAULT;

    pin = (const uint8_t *)arg;

    if (*pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    if (!chip->ops || !chip->ops->intr_disable)
    {
        return -ENOSYS;
    }

    return chip->ops->intr_disable(chip, *pin);
}

/**
 * @brief 处理 MK_GPIO_IOC_INTR_GET_PENDING — 读取并清除
 */
static int gpio_ioctl_intr_get_pending(mk_gpio_chip_t *chip, void *arg)
{
    uint16_t *pval;

    if (!arg) return -EINVAL;
    if (mk_access_ok(VERIFY_WRITE, arg, sizeof(uint16_t)))
        return -EFAULT;

    pval = (uint16_t *)arg;
    *pval = chip->intr_pending;
    chip->intr_pending = 0;

    return 0;
}

/**
 * @brief 处理 MK_GPIO_IOC_SET_FAST
 */
static int gpio_ioctl_set_fast(mk_gpio_chip_t *chip, void *arg)
{
    int enabled;
    int ret;

    if (!arg) return -EINVAL;
    if (mk_access_ok(VERIFY_READ, arg, sizeof(int)))
        return -EFAULT;

    enabled = *(const int *)arg;
    if (enabled != 0 && enabled != 1)
    {
        return -EINVAL;
    }

    if (chip->ops && chip->ops->set_fast_mode)
    {
        ret = chip->ops->set_fast_mode(chip, enabled);
        if (ret < 0)
        {
            return ret;
        }
    }

    if (enabled)
    {
        chip->flags |= GPIO_CHIP_FLAG_FAST_MODE;
    }
    else
    {
        chip->flags &= (uint8_t)(~GPIO_CHIP_FLAG_FAST_MODE);
    }

    return 0;
}

/* ================================================================
 * Chardev 操作接口
 * ================================================================ */

/**
 * @brief GPIO chardev 打开操作
 */
static int gpio_chardev_open(void *priv, int flags)
{
    mk_gpio_chip_t *chip = (mk_gpio_chip_t *)priv;

    if (!chip || !chip->ops || !chip->ops->init)
    {
        return -EINVAL;
    }

    (void)flags;

    return chip->ops->init(chip);
}

/**
 * @brief GPIO chardev 关闭操作
 *
 * chardev 框架层 open_count 保证仅在最后一次关闭时调用此函数。
 */
static int gpio_chardev_close(void *priv)
{
    mk_gpio_chip_t *chip = (mk_gpio_chip_t *)priv;

    if (!chip || !chip->ops || !chip->ops->deinit)
    {
        return -EINVAL;
    }

    chip->ops->deinit(chip);
    return 0;
}

/**
 * @brief GPIO chardev 写操作 — 端口写入
 *
 * 将缓冲区前 2 字节解释为 uint16_t 端口值（小端序），写入端口输出寄存器。
 * 若 len < 2 则忽略（部分写入无意义）。
 *
 * @return 成功返回 2（写入字节数），失败返回负值
 */
static int gpio_chardev_write(void *priv, const uint8_t *buf,
                               size_t len, int flags)
{
    mk_gpio_chip_t *chip = (mk_gpio_chip_t *)priv;
    uint16_t port_val;
    int ret;

    (void)flags;

    if (!chip || !buf || len < 2)
    {
        return -EINVAL;
    }

    if (!chip->ops || !chip->ops->write_port)
    {
        return -ENOSYS;
    }

    port_val = (uint16_t)buf[0] | ((uint16_t)buf[1] << 8);
    ret = chip->ops->write_port(chip, port_val);
    if (ret < 0)
    {
        return ret;
    }

    return 2;
}

/**
 * @brief GPIO chardev 读操作 — 端口读取
 *
 * 读取端口输入寄存器，以小端序写入缓冲区。
 * 若 len < 2 则不读取。
 *
 * @return 成功返回 2（读取字节数），失败返回负值
 */
static int gpio_chardev_read(void *priv, uint8_t *buf, size_t len,
                              int flags)
{
    mk_gpio_chip_t *chip = (mk_gpio_chip_t *)priv;
    uint16_t val;
    int ret;

    (void)flags;

    if (!chip || !buf || len < 2)
    {
        return -EINVAL;
    }

    if (!chip->ops || !chip->ops->read_port)
    {
        return -ENOSYS;
    }

    ret = chip->ops->read_port(chip, &val);
    if (ret < 0)
    {
        return ret;
    }

    buf[0] = (uint8_t)(val & 0xFF);
    buf[1] = (uint8_t)((val >> 8) & 0xFF);

    return 2;
}

/**
 * @brief GPIO chardev ioctl 操作
 *
 * 正常模式下持有 spinlock 保护并发访问。
 * 快速模式下跳过锁和参数校验，直接调用硬件操作。
 * SET_FAST / INTR_* 等配置类命令始终持有锁。
 *
 * 支持的命令:
 *   MK_GPIO_IOC_SET_PIN_CONFIG / GET_PIN_CONFIG — 引脚配置
 *   MK_GPIO_IOC_WRITE_PIN / READ_PIN / TOGGLE_PIN — 引脚读写翻转
 *   MK_GPIO_IOC_WRITE_PORT / READ_PORT — 端口读写
 *   MK_GPIO_IOC_INTR_ENABLE / DISABLE / GET_PENDING — 中断控制
 *   MK_GPIO_IOC_SET_FAST / GET_FAST — 快速模式
 */
static int gpio_chardev_ioctl(void *priv, int cmd, void *arg)
{
    mk_gpio_chip_t *chip = (mk_gpio_chip_t *)priv;
    mword_t s;
    int is_fast;
    int ret;

    if (!chip)
    {
        return -EINVAL;
    }

    is_fast = (chip->flags & GPIO_CHIP_FLAG_FAST_MODE) ? 1 : 0;

    /* 配置类命令（SET_FAST、中断*）和正常模式始终持有 spinlock */
    if (!is_fast || cmd == MK_GPIO_IOC_SET_FAST ||
        cmd == MK_GPIO_IOC_INTR_ENABLE || cmd == MK_GPIO_IOC_INTR_DISABLE ||
        cmd == MK_GPIO_IOC_INTR_GET_PENDING)
    {
        s = mk_spinlock_lock(&chip->lock);
    }

    switch (cmd)
    {
    /* ---- 引脚配置 ---- */
    case MK_GPIO_IOC_SET_PIN_CONFIG:
        ret = gpio_ioctl_set_pin_config(chip, arg);
        break;

    case MK_GPIO_IOC_GET_PIN_CONFIG:
        ret = gpio_ioctl_get_pin_config(chip, arg);
        break;

    /* ---- 引脚读写翻转 ---- */
    case MK_GPIO_IOC_WRITE_PIN:
        ret = gpio_ioctl_write_pin(chip, arg);
        break;

    case MK_GPIO_IOC_READ_PIN:
        ret = gpio_ioctl_read_pin(chip, arg);
        break;

    case MK_GPIO_IOC_TOGGLE_PIN:
        ret = gpio_ioctl_toggle_pin(chip, arg);
        break;

    /* ---- 端口读写 ---- */
    case MK_GPIO_IOC_WRITE_PORT:
        ret = gpio_ioctl_write_port(chip, arg);
        break;

    case MK_GPIO_IOC_READ_PORT:
        ret = gpio_ioctl_read_port(chip, arg);
        break;

    /* ---- 中断控制 ---- */
    case MK_GPIO_IOC_INTR_ENABLE:
        ret = gpio_ioctl_intr_enable(chip, arg);
        break;

    case MK_GPIO_IOC_INTR_DISABLE:
        ret = gpio_ioctl_intr_disable(chip, arg);
        break;

    case MK_GPIO_IOC_INTR_GET_PENDING:
        ret = gpio_ioctl_intr_get_pending(chip, arg);
        break;

    /* ---- 快速模式 ---- */
    case MK_GPIO_IOC_SET_FAST:
        ret = gpio_ioctl_set_fast(chip, arg);
        break;

    case MK_GPIO_IOC_GET_FAST:
        if (!arg) { ret = -EINVAL; break; }
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(int)))
        {
            ret = -EFAULT;
            break;
        }
        *(int *)arg = is_fast;
        ret = 0;
        break;

    default:
        /* 透传给驱动厂商自定义 ioctl (如 MK_GPIO_IOC_SET_PIN_FUNC) */
        if (chip->ops && chip->ops->ioctl)
            ret = chip->ops->ioctl(chip, cmd, arg);
        else
            ret = -ENOSYS;
        break;
    }

    if (!is_fast || cmd == MK_GPIO_IOC_SET_FAST ||
        cmd == MK_GPIO_IOC_INTR_ENABLE || cmd == MK_GPIO_IOC_INTR_DISABLE ||
        cmd == MK_GPIO_IOC_INTR_GET_PENDING)
    {
        mk_spinlock_set(&chip->lock, s);
    }

    return ret;
}

/**
 * @brief GPIO chardev poll 操作
 *
 * - POLLIN: 中断待处理时有数据可读
 * - POLLOUT: 始终可写
 */
static int gpio_chardev_poll(void *priv, int events)
{
    mk_gpio_chip_t *chip = (mk_gpio_chip_t *)priv;
    int revents = 0;
    mword_t s;

    if (!chip)
    {
        return POLLERR;
    }

    if (events & POLLIN)
    {
        s = mk_spinlock_lock(&chip->lock);
        if (chip->intr_pending != 0)
        {
            revents |= POLLIN;
        }
        mk_spinlock_set(&chip->lock, s);
    }

    if (events & POLLOUT)
    {
        revents |= POLLOUT;
    }

    return revents;
}

/* ================================================================
 * 核心层初始化
 * ================================================================ */

/**
 * @brief GPIO 核心层初始化
 *
 * 初始化 gpio_chip_list_lock mutex。
 * 使用 MK_INIT_LOW_HARD(102) 确保在驱动 MK_INIT_HIGH_HAD(103) 调用
 * mk_gpio_chip_register 之前完成初始化。
 */
static void gpio_core_init(void)
{
    mk_mutex_init(&gpio_chip_list_lock);
}

MK_INIT_LOW_HARD(gpio_core_init);

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_gpio_chip_register);
MK_EXPORT_SYMBOL(mk_gpio_chip_find);
MK_EXPORT_SYMBOL(mk_gpio_chip_unregister);
