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
#include <fcntl.h>
#include <err.h>
#include <poll.h>
#include <string.h>
#include <thread.h>
#include <auto_call.h>
#include <mutex.h>

/**
 * @brief 全局 GPIO 芯片链表
 *
 * 写操作仅在初始化阶段发生（gpio_chip_register），
 * 读操作在运行时发生（gpio_chip_find*）。由 gpio_chip_list_lock 保护。
 */
static slist_head_t gpio_chip_list = SLIST_HEAD_INIT(gpio_chip_list);

/**
 * @brief 全局 GPIO 芯片链表互斥锁
 */
static mutex_t gpio_chip_list_lock;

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
static const chardev_ops_t gpio_chardev_ops = {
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
static const gpio_pin_config_t gpio_default_pin_cfg = {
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

int gpio_chip_register(gpio_chip_t *chip)
{
    gpio_chip_t *exist;
    int ret = 0;
    int i;

    if (!chip || !chip->name || !chip->ops)
    {
        return -EINVAL;
    }

    mutex_lock(&gpio_chip_list_lock);

    /* 检查重复 chip_id */
    slist_foreach(exist, &gpio_chip_list, node)
    {
        if (exist->chip_id == chip->chip_id)
        {
            ret = -EEXIST;
            goto out;
        }
    }

    /* 检查重复名称 */
    slist_foreach(exist, &gpio_chip_list, node)
    {
        if (exist->name && chip->name &&
            strcmp(exist->name, chip->name) == 0)
        {
            ret = -EEXIST;
            goto out;
        }
    }

    /* 初始化同步对象 */
    spinlock_init(&chip->lock);
    ref_counter_init(&chip->ref);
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
    ret = chardev_register(&chip->dev);
    if (ret < 0)
    {
        goto out;
    }

    /* 加入全局列表 */
    INIT_SLIST_HEAD(&chip->node);
    slist_add_append(&gpio_chip_list, &chip->node);

out:
    mutex_unlock(&gpio_chip_list_lock);
    return ret;
}

gpio_chip_t *gpio_chip_find(int chip_id)
{
    gpio_chip_t *chip;
    gpio_chip_t *found = NULL;

    mutex_lock(&gpio_chip_list_lock);

    slist_foreach(chip, &gpio_chip_list, node)
    {
        if (chip->chip_id == (uint8_t)chip_id)
        {
            found = chip;
            ref_counter_inc(&found->ref);
            break;
        }
    }

    mutex_unlock(&gpio_chip_list_lock);
    return found;
}

gpio_chip_t *gpio_chip_find_by_name(const char *name)
{
    gpio_chip_t *chip;
    gpio_chip_t *found = NULL;

    if (!name)
    {
        return NULL;
    }

    mutex_lock(&gpio_chip_list_lock);

    slist_foreach(chip, &gpio_chip_list, node)
    {
        if (chip->name && strcmp(chip->name, name) == 0)
        {
            found = chip;
            ref_counter_inc(&found->ref);
            break;
        }
    }

    mutex_unlock(&gpio_chip_list_lock);
    return found;
}

int gpio_chip_unregister(gpio_chip_t *chip)
{
    gpio_chip_t *iter;
    bool_t found = FALSE;

    if (!chip)
    {
        return -EINVAL;
    }

    mutex_lock(&gpio_chip_list_lock);

    /* 验证芯片确实在全局链表中 */
    slist_foreach(iter, &gpio_chip_list, node)
    {
        if (iter == chip)
        {
            found = TRUE;
            break;
        }
    }

    if (!found)
    {
        mutex_unlock(&gpio_chip_list_lock);
        return -ENOENT;
    }

    /* 从全局链表移除 */
    slist_del(&chip->node);

    mutex_unlock(&gpio_chip_list_lock);

    /* 注销内嵌 chardev */
    return chardev_unregister(&chip->dev);
}

void gpio_chip_put(gpio_chip_t *chip)
{
    if (!chip)
    {
        return;
    }

    ref_counter_dec(&chip->ref);
}

/* ================================================================
 * 中断通知（ISR 安全）
 * ================================================================ */

bool_t gpio_chip_intr_notify(gpio_chip_t *chip, uint8_t pin)
{
    mword_t s;
    bool_t ret;

    if (!chip || pin >= GPIO_PINS_PER_CHIP)
    {
        return FALSE;
    }

    /* ISR 与线程并发保护 intr_pending */
    s = spinlock_lock(&chip->lock);
    chip->intr_pending |= GPIO_PIN_MASK(pin);
    spinlock_set(&chip->lock, s);

    /*
     * chardev_poll_notify 在锁外调用：
     * spinlock 仅保护 intr_pending 位操作，
     * chardev_poll_notify 本身是 ISR 安全的。
     */
    ret = chardev_poll_notify(&chip->dev);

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
static int gpio_validate_pin_config(const gpio_pin_config_t *cfg)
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
 * @brief 处理 GPIO_IOC_SET_PIN_CONFIG
 */
static int gpio_ioctl_set_pin_config(gpio_chip_t *chip, void *arg)
{
    const gpio_pin_config_t *cfg;
    int ret;

    if (!arg)
    {
        return -EINVAL;
    }

    cfg = (const gpio_pin_config_t *)arg;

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
 * @brief 处理 GPIO_IOC_GET_PIN_CONFIG
 */
static int gpio_ioctl_get_pin_config(gpio_chip_t *chip, void *arg)
{
    gpio_pin_config_t *cfg;

    if (!arg)
    {
        return -EINVAL;
    }

    cfg = (gpio_pin_config_t *)arg;

    if (cfg->pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    /* 从缓存读取 */
    *cfg = chip->pin_cfgs[cfg->pin];

    return 0;
}

/**
 * @brief 处理 GPIO_IOC_WRITE_PIN
 */
static int gpio_ioctl_write_pin(gpio_chip_t *chip, void *arg)
{
    const gpio_pin_value_t *pv;

    if (!arg)
    {
        return -EINVAL;
    }

    pv = (const gpio_pin_value_t *)arg;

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
 * @brief 处理 GPIO_IOC_READ_PIN
 */
static int gpio_ioctl_read_pin(gpio_chip_t *chip, void *arg)
{
    gpio_pin_value_t *pv;
    uint8_t read_val;
    int ret;

    if (!arg)
    {
        return -EINVAL;
    }

    pv = (gpio_pin_value_t *)arg;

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
 * @brief 处理 GPIO_IOC_TOGGLE_PIN
 */
static int gpio_ioctl_toggle_pin(gpio_chip_t *chip, void *arg)
{
    const uint8_t *pin;

    if (!arg)
    {
        return -EINVAL;
    }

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
 * @brief 处理 GPIO_IOC_WRITE_PORT
 */
static int gpio_ioctl_write_port(gpio_chip_t *chip, void *arg)
{
    const gpio_port_value_t *pv;

    if (!arg)
    {
        return -EINVAL;
    }

    pv = (const gpio_port_value_t *)arg;

    if (!chip->ops || !chip->ops->write_port)
    {
        return -ENOSYS;
    }

    return chip->ops->write_port(chip, pv->value);
}

/**
 * @brief 处理 GPIO_IOC_READ_PORT
 */
static int gpio_ioctl_read_port(gpio_chip_t *chip, void *arg)
{
    gpio_port_value_t *pv;
    uint16_t val;
    int ret;

    if (!arg)
    {
        return -EINVAL;
    }

    pv = (gpio_port_value_t *)arg;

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
 * @brief 处理 GPIO_IOC_INTR_ENABLE
 */
static int gpio_ioctl_intr_enable(gpio_chip_t *chip, void *arg)
{
    const gpio_intr_config_t *icfg;

    if (!arg)
    {
        return -EINVAL;
    }

    icfg = (const gpio_intr_config_t *)arg;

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
 * @brief 处理 GPIO_IOC_INTR_DISABLE
 */
static int gpio_ioctl_intr_disable(gpio_chip_t *chip, void *arg)
{
    const uint8_t *pin;

    if (!arg)
    {
        return -EINVAL;
    }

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
 * @brief 处理 GPIO_IOC_INTR_GET_PENDING — 读取并清除
 */
static int gpio_ioctl_intr_get_pending(gpio_chip_t *chip, void *arg)
{
    uint16_t *pval;

    if (!arg)
    {
        return -EINVAL;
    }

    pval = (uint16_t *)arg;
    *pval = chip->intr_pending;
    chip->intr_pending = 0;

    return 0;
}

/**
 * @brief 处理 GPIO_IOC_SET_FAST
 */
static int gpio_ioctl_set_fast(gpio_chip_t *chip, void *arg)
{
    int enabled;
    int ret;

    if (!arg)
    {
        return -EINVAL;
    }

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
    gpio_chip_t *chip = (gpio_chip_t *)priv;

    if (!chip || !chip->ops || !chip->ops->init)
    {
        return -EINVAL;
    }

    (void)flags;
    return chip->ops->init(chip);
}

/**
 * @brief GPIO chardev 关闭操作
 */
static int gpio_chardev_close(void *priv)
{
    gpio_chip_t *chip = (gpio_chip_t *)priv;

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
    gpio_chip_t *chip = (gpio_chip_t *)priv;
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
    gpio_chip_t *chip = (gpio_chip_t *)priv;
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
 *   GPIO_IOC_SET_PIN_CONFIG / GET_PIN_CONFIG — 引脚配置
 *   GPIO_IOC_WRITE_PIN / READ_PIN / TOGGLE_PIN — 引脚读写翻转
 *   GPIO_IOC_WRITE_PORT / READ_PORT — 端口读写
 *   GPIO_IOC_INTR_ENABLE / DISABLE / GET_PENDING — 中断控制
 *   GPIO_IOC_SET_FAST / GET_FAST — 快速模式
 */
static int gpio_chardev_ioctl(void *priv, int cmd, void *arg)
{
    gpio_chip_t *chip = (gpio_chip_t *)priv;
    mword_t s;
    int is_fast;
    int ret;

    if (!chip)
    {
        return -EINVAL;
    }

    is_fast = (chip->flags & GPIO_CHIP_FLAG_FAST_MODE) ? 1 : 0;

    /* 配置类命令（SET_FAST、中断*）和正常模式始终持有 spinlock */
    if (!is_fast || cmd == GPIO_IOC_SET_FAST ||
        cmd == GPIO_IOC_INTR_ENABLE || cmd == GPIO_IOC_INTR_DISABLE ||
        cmd == GPIO_IOC_INTR_GET_PENDING)
    {
        s = spinlock_lock(&chip->lock);
    }

    switch (cmd)
    {
    /* ---- 引脚配置 ---- */
    case GPIO_IOC_SET_PIN_CONFIG:
        ret = gpio_ioctl_set_pin_config(chip, arg);
        break;

    case GPIO_IOC_GET_PIN_CONFIG:
        ret = gpio_ioctl_get_pin_config(chip, arg);
        break;

    /* ---- 引脚读写翻转 ---- */
    case GPIO_IOC_WRITE_PIN:
        ret = gpio_ioctl_write_pin(chip, arg);
        break;

    case GPIO_IOC_READ_PIN:
        ret = gpio_ioctl_read_pin(chip, arg);
        break;

    case GPIO_IOC_TOGGLE_PIN:
        ret = gpio_ioctl_toggle_pin(chip, arg);
        break;

    /* ---- 端口读写 ---- */
    case GPIO_IOC_WRITE_PORT:
        ret = gpio_ioctl_write_port(chip, arg);
        break;

    case GPIO_IOC_READ_PORT:
        ret = gpio_ioctl_read_port(chip, arg);
        break;

    /* ---- 中断控制 ---- */
    case GPIO_IOC_INTR_ENABLE:
        ret = gpio_ioctl_intr_enable(chip, arg);
        break;

    case GPIO_IOC_INTR_DISABLE:
        ret = gpio_ioctl_intr_disable(chip, arg);
        break;

    case GPIO_IOC_INTR_GET_PENDING:
        ret = gpio_ioctl_intr_get_pending(chip, arg);
        break;

    /* ---- 快速模式 ---- */
    case GPIO_IOC_SET_FAST:
        ret = gpio_ioctl_set_fast(chip, arg);
        break;

    case GPIO_IOC_GET_FAST:
        if (!arg)
        {
            ret = -EINVAL;
            break;
        }
        *(int *)arg = is_fast;
        ret = 0;
        break;

    default:
        ret = -ENOSYS;
        break;
    }

    if (!is_fast || cmd == GPIO_IOC_SET_FAST ||
        cmd == GPIO_IOC_INTR_ENABLE || cmd == GPIO_IOC_INTR_DISABLE ||
        cmd == GPIO_IOC_INTR_GET_PENDING)
    {
        spinlock_set(&chip->lock, s);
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
    gpio_chip_t *chip = (gpio_chip_t *)priv;
    int revents = 0;
    mword_t s;

    if (!chip)
    {
        return POLLERR;
    }

    if (events & POLLIN)
    {
        s = spinlock_lock(&chip->lock);
        if (chip->intr_pending != 0)
        {
            revents |= POLLIN;
        }
        spinlock_set(&chip->lock, s);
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
 * 使用 INIT_LOW_HARD(102) 确保在驱动 INIT_HIGH_HAD(103) 调用
 * gpio_chip_register 之前完成初始化。
 */
static void gpio_core_init(void)
{
    mutex_init(&gpio_chip_list_lock);
}

INIT_LOW_HARD(gpio_core_init);
