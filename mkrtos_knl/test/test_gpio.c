/**
 * @file test_gpio.c
 * @author ATShining (1358745329@qq.com)
 * @brief GPIO 子系统测试套件 — Mock 驱动 + 中断 + 校验
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <test.h>
#include <gpio_core.h>
#include <chardev.h>
#include <string.h>
#include <err.h>
#include <fcntl.h>
#include <poll.h>

/* ================================================================
 * Mock GPIO 驱动
 * ================================================================ */

static uint8_t mock_pin_values[16];
static uint8_t mock_pin_inputs[16];
static mk_gpio_pin_config_t mock_pin_cfgs[16];
static uint16_t mock_port_value;
static int mock_fast_mode;
static uint16_t mock_intr_enabled;   /* 中断启用的引脚位掩码 */
static uint8_t mock_intr_trigger[16]; /* 各引脚的中断触发类型 */

static int mock_init(mk_gpio_chip_t *chip) { (void)chip; return 0; }
static void mock_deinit(mk_gpio_chip_t *chip) { (void)chip; }

static int mock_configure_pin(mk_gpio_chip_t *chip,
                               const mk_gpio_pin_config_t *cfg)
{
    (void)chip;
    if (!cfg || cfg->pin >= GPIO_PINS_PER_CHIP) return -EINVAL;
    mock_pin_cfgs[cfg->pin] = *cfg;
    return 0;
}

static int mock_write_pin(mk_gpio_chip_t *chip, uint8_t pin, uint8_t value)
{
    (void)chip;
    if (pin >= GPIO_PINS_PER_CHIP) return -EINVAL;
    mock_pin_values[pin] = value ? 1 : 0;
    return 0;
}

static int mock_read_pin(mk_gpio_chip_t *chip, uint8_t pin, uint8_t *value)
{
    (void)chip;
    if (pin >= GPIO_PINS_PER_CHIP || !value) return -EINVAL;
    *value = mock_pin_inputs[pin];
    return 0;
}

static int mock_toggle_pin(mk_gpio_chip_t *chip, uint8_t pin)
{
    (void)chip;
    if (pin >= GPIO_PINS_PER_CHIP) return -EINVAL;
    mock_pin_values[pin] = mock_pin_values[pin] ? 0 : 1;
    return 0;
}

static int mock_write_port(mk_gpio_chip_t *chip, uint16_t value)
{
    (void)chip;
    mock_port_value = value;
    return 0;
}

static int mock_read_port(mk_gpio_chip_t *chip, uint16_t *value)
{
    (void)chip;
    if (!value) return -EINVAL;
    *value = mock_port_value;
    return 0;
}

static int mock_intr_enable(mk_gpio_chip_t *chip, uint8_t pin,
                             uint8_t trigger)
{
    (void)chip;
    if (pin >= GPIO_PINS_PER_CHIP) return -EINVAL;
    if (trigger > GPIO_INTR_TRIG_BOTH) return -EINVAL;
    mock_intr_enabled |= GPIO_PIN_MASK(pin);
    mock_intr_trigger[pin] = trigger;
    return 0;
}

static int mock_intr_disable(mk_gpio_chip_t *chip, uint8_t pin)
{
    (void)chip;
    if (pin >= GPIO_PINS_PER_CHIP) return -EINVAL;
    mock_intr_enabled &= (uint16_t)(~GPIO_PIN_MASK(pin));
    mock_intr_trigger[pin] = 0;
    return 0;
}

static int mock_set_fast_mode(mk_gpio_chip_t *chip, int enabled)
{
    (void)chip;
    mock_fast_mode = enabled;
    return 0;
}

static const mk_gpio_chip_ops_t mock_ops = {
    .init           = mock_init,
    .deinit         = mock_deinit,
    .configure_pin  = mock_configure_pin,
    .write_pin      = mock_write_pin,
    .read_pin       = mock_read_pin,
    .toggle_pin     = mock_toggle_pin,
    .write_port     = mock_write_port,
    .read_port      = mock_read_port,
    .intr_enable    = mock_intr_enable,
    .intr_disable   = mock_intr_disable,
    .set_fast_mode  = mock_set_fast_mode,
};

static mk_gpio_chip_t mock_chip;
static int mock_chip_registered = 0;

static void mock_chip_reset(void)
{
    int i;

    memset(mock_pin_values, 0, sizeof(mock_pin_values));
    memset(mock_pin_inputs, 0, sizeof(mock_pin_inputs));
    mock_port_value = 0;
    mock_fast_mode = 0;
    mock_intr_enabled = 0;
    memset(mock_intr_trigger, 0, sizeof(mock_intr_trigger));

    mock_chip.flags = 0;
    mock_chip.intr_pending = 0;

    for (i = 0; i < GPIO_PINS_PER_CHIP; i++)
    {
        mock_pin_cfgs[i].pin   = (uint16_t)i;
        mock_pin_cfgs[i].mode  = 0x00;
        mock_pin_cfgs[i].otype = 0x00;
        mock_pin_cfgs[i].speed = 0x00;
        mock_pin_cfgs[i].pupd  = 0x00;
        mock_pin_cfgs[i].af    = 0;
        mock_chip.pin_cfgs[i]  = mock_pin_cfgs[i];
    }
}

static void mock_chip_ensure_registered(void)
{
    if (!mock_chip_registered)
    {
        memset(&mock_chip, 0, sizeof(mock_chip));
        mock_chip.chip_id = 99;
        mock_chip.name    = "test_gpio0";
        mock_chip.hw_base = NULL;
        mock_chip.ops     = &mock_ops;

        mk_gpio_chip_register(&mock_chip);
        mock_chip_reset();
        mock_chip_registered = 1;
    }
}

/* ================================================================
 * 测试用例 — 注册与查找
 * ================================================================ */

static int test_gpio_chip_register_find(void)
{
    mk_gpio_chip_t *found;

    mock_chip_ensure_registered();
    found = mk_gpio_chip_find(99);
    TEST_ASSERT(found != NULL, "chip_find by id");
    TEST_ASSERT(found == &mock_chip, "correct chip");
    found = gpio_chip_find_by_name("test_gpio0");
    TEST_ASSERT(found != NULL, "chip_find by name");
    found = mk_gpio_chip_find(999);
    TEST_ASSERT(found == NULL, "nonexistent id -> NULL");
    found = gpio_chip_find_by_name("nonexistent");
    TEST_ASSERT(found == NULL, "nonexistent name -> NULL");
    return 0;
}

static int test_gpio_duplicate_reject(void)
{
    mk_gpio_chip_t dup;
    mock_chip_ensure_registered();

    memset(&dup, 0, sizeof(dup));
    dup.chip_id = 99; dup.name = "test_dup"; dup.ops = &mock_ops;
    TEST_ASSERT(mk_gpio_chip_register(&dup) == -EEXIST, "dup chip_id");
    dup.chip_id = 98; dup.name = "test_gpio0";
    TEST_ASSERT(mk_gpio_chip_register(&dup) == -EEXIST, "dup name");
    return 0;
}

static int test_gpio_register_null(void)
{
    mk_gpio_chip_t nc;
    mock_chip_ensure_registered();

    TEST_ASSERT(mk_gpio_chip_register(NULL) == -EINVAL, "NULL chip");
    memset(&nc, 0, sizeof(nc)); nc.chip_id = 97; nc.ops = &mock_ops;
    TEST_ASSERT(mk_gpio_chip_register(&nc) == -EINVAL, "NULL name");
    nc.name = "test_nc"; nc.ops = NULL;
    TEST_ASSERT(mk_gpio_chip_register(&nc) == -EINVAL, "NULL ops");
    return 0;
}

static int test_gpio_chardev_integration(void)
{
    mk_chardev_t *dev;
    mock_chip_ensure_registered();
    dev = mk_chardev_find("test_gpio0");
    TEST_ASSERT(dev != NULL, "mk_chardev_find");
    TEST_ASSERT((mk_gpio_chip_t *)dev->priv == &mock_chip, "priv");
    TEST_ASSERT(dev->ops != NULL, "ops");
    return 0;
}

/* ================================================================
 * 测试用例 — 引脚配置
 * ================================================================ */

static int test_gpio_ioctl_set_get_pin_config(void)
{
    mk_chardev_t *dev;
    mk_gpio_pin_config_t cfg;
    mk_gpio_pin_config_t get_cfg;
    int ret;

    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    cfg.pin = 5; cfg.mode = 0x01; cfg.otype = 0x00;
    cfg.speed = 0x03; cfg.pupd = 0x01; cfg.af = 0;
    ret = mk_chardev_ioctl(dev, MK_GPIO_IOC_SET_PIN_CONFIG, &cfg);
    TEST_ASSERT(ret == 0, "SET_PIN_CONFIG");

    get_cfg.pin = 5;
    ret = mk_chardev_ioctl(dev, MK_GPIO_IOC_GET_PIN_CONFIG, &get_cfg);
    TEST_ASSERT(ret == 0, "GET_PIN_CONFIG");
    TEST_ASSERT(get_cfg.mode == cfg.mode, "mode");
    TEST_ASSERT(get_cfg.speed == cfg.speed, "speed");
    TEST_ASSERT(get_cfg.pupd == cfg.pupd, "pupd");
    return 0;
}

static int test_gpio_ioctl_config_validation(void)
{
    mk_chardev_t *dev;
    mk_gpio_pin_config_t cfg;
    int ret;

    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    /*
     * AF 模式校验：af 字段为 4 位位域 (>15 值被编译器阻止)。
     * mode 字段为 2 位位域 (>3 值被编译器阻止)。
     * 此处仅验证合法值能正常往返。
     */

    /* 合法 AF 模式配置 */
    cfg.pin = 7; cfg.mode = 0x02; /* AF */
    cfg.otype = 0x00; cfg.speed = 0x02;
    cfg.pupd = 0x00; cfg.af = 15;
    ret = mk_chardev_ioctl(dev, MK_GPIO_IOC_SET_PIN_CONFIG, &cfg);
    TEST_ASSERT(ret == 0, "AF mode cfg should succeed");

    /* 往返验证 */
    cfg.pin = 7;
    ret = mk_chardev_ioctl(dev, MK_GPIO_IOC_GET_PIN_CONFIG, &cfg);
    TEST_ASSERT(ret == 0 && cfg.mode == 0x02 && cfg.af == 15,
                "AF cfg roundtrip");

    return 0;
}

/* ================================================================
 * 测试用例 — 引脚读写翻转
 * ================================================================ */

static int test_gpio_ioctl_write_read_pin(void)
{
    mk_chardev_t *dev;
    mk_gpio_pin_value_t pv;
    int ret;

    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    pv.pin = 3; pv.value = 1;
    ret = mk_chardev_ioctl(dev, MK_GPIO_IOC_WRITE_PIN, &pv);
    TEST_ASSERT(ret == 0 && mock_pin_values[3] == 1, "write high");
    pv.value = 0;
    ret = mk_chardev_ioctl(dev, MK_GPIO_IOC_WRITE_PIN, &pv);
    TEST_ASSERT(ret == 0 && mock_pin_values[3] == 0, "write low");

    mock_pin_inputs[7] = 1;
    pv.pin = 7;
    ret = mk_chardev_ioctl(dev, MK_GPIO_IOC_READ_PIN, &pv);
    TEST_ASSERT(ret == 0 && pv.value == 1, "read high");
    mock_pin_inputs[7] = 0;
    ret = mk_chardev_ioctl(dev, MK_GPIO_IOC_READ_PIN, &pv);
    TEST_ASSERT(ret == 0 && pv.value == 0, "read low");
    return 0;
}

static int test_gpio_ioctl_toggle_pin(void)
{
    mk_chardev_t *dev;
    uint8_t pin = 2;
    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    mock_pin_values[2] = 0;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_TOGGLE_PIN, &pin) == 0
                && mock_pin_values[2] == 1, "toggle 0->1");
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_TOGGLE_PIN, &pin) == 0
                && mock_pin_values[2] == 0, "toggle 1->0");
    return 0;
}

/* ================================================================
 * 测试用例 — 端口读写 (ioctl + chardev write/read)
 * ================================================================ */

static int test_gpio_ioctl_write_read_port(void)
{
    mk_chardev_t *dev;
    mk_gpio_port_value_t pv;
    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    pv.value = 0xAA55;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_WRITE_PORT, &pv) == 0
                && mock_port_value == 0xAA55, "WRITE_PORT");

    pv.value = 0;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_READ_PORT, &pv) == 0
                && pv.value == 0xAA55, "READ_PORT");
    return 0;
}

static int test_gpio_chardev_write_read_port(void)
{
    mk_chardev_t *dev;
    uint8_t buf[4];
    int ret;

    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    /* mk_chardev_write: 写 2 字节 = 端口值 0x1234 */
    buf[0] = 0x34; buf[1] = 0x12;
    ret = mk_chardev_write(dev, buf, 2, 0);
    TEST_ASSERT(ret == 2 && mock_port_value == 0x1234, "mk_chardev_write port");

    /* mk_chardev_read: 读 2 字节 = 端口值 */
    mock_port_value = 0xABCD;
    buf[0] = 0; buf[1] = 0;
    ret = mk_chardev_read(dev, buf, 2, 0);
    TEST_ASSERT(ret == 2 && buf[0] == 0xCD && buf[1] == 0xAB,
                "mk_chardev_read port");

    /* len < 2 应返回 -EINVAL */
    ret = mk_chardev_write(dev, buf, 1, 0);
    TEST_ASSERT(ret == -EINVAL, "mk_chardev_write len<2");
    ret = mk_chardev_read(dev, buf, 1, 0);
    TEST_ASSERT(ret == -EINVAL, "mk_chardev_read len<2");

    return 0;
}

/* ================================================================
 * 测试用例 — 快速模式
 * ================================================================ */

static int test_gpio_ioctl_fast_mode(void)
{
    mk_chardev_t *dev;
    int fast;
    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    fast = 999;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_GET_FAST, &fast) == 0
                && fast == 0, "default fast=0");

    fast = 1;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_SET_FAST, &fast) == 0
                && mock_fast_mode == 1, "SET_FAST 1");

    fast = 0;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_GET_FAST, &fast) == 0
                && fast == 1, "GET_FAST after set");

    fast = 0;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_SET_FAST, &fast) == 0
                && mock_fast_mode == 0, "SET_FAST 0");
    return 0;
}

static int test_gpio_fast_mode_write(void)
{
    mk_chardev_t *dev;
    mk_gpio_pin_value_t pv;
    int fast = 1;
    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    mk_chardev_ioctl(dev, MK_GPIO_IOC_SET_FAST, &fast);
    pv.pin = 5; pv.value = 1;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_WRITE_PIN, &pv) == 0
                && mock_pin_values[5] == 1, "fast mode write");

    fast = 0; mk_chardev_ioctl(dev, MK_GPIO_IOC_SET_FAST, &fast);
    return 0;
}

static int test_gpio_fast_bad_value(void)
{
    mk_chardev_t *dev;
    int fast;
    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    fast = 2;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_SET_FAST, &fast) == -EINVAL,
                "SET_FAST 2 -> -EINVAL");
    fast = -1;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_SET_FAST, &fast) == -EINVAL,
                "SET_FAST -1 -> -EINVAL");
    return 0;
}

/* ================================================================
 * 测试用例 — 中断
 * ================================================================ */

static int test_gpio_intr_enable_disable(void)
{
    mk_chardev_t *dev;
    mk_gpio_intr_config_t icfg;
    uint8_t pin;
    int ret;

    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    /* 启用中断 */
    icfg.pin = 3; icfg.trigger = GPIO_INTR_TRIG_RISING;
    ret = mk_chardev_ioctl(dev, MK_GPIO_IOC_INTR_ENABLE, &icfg);
    TEST_ASSERT(ret == 0, "INTR_ENABLE");
    TEST_ASSERT((mock_intr_enabled & GPIO_PIN_MASK(3)) != 0,
                "intr bit set");
    TEST_ASSERT(mock_intr_trigger[3] == GPIO_INTR_TRIG_RISING,
                "trigger type");

    /* 禁用中断 */
    pin = 3;
    ret = mk_chardev_ioctl(dev, MK_GPIO_IOC_INTR_DISABLE, &pin);
    TEST_ASSERT(ret == 0, "INTR_DISABLE");
    TEST_ASSERT((mock_intr_enabled & GPIO_PIN_MASK(3)) == 0,
                "intr bit cleared");
    TEST_ASSERT(mock_intr_trigger[3] == 0, "trigger cleared");

    return 0;
}

static int test_gpio_intr_get_pending(void)
{
    mk_chardev_t *dev;
    uint16_t pending;

    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    /* 初始无中断 */
    pending = 999;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_INTR_GET_PENDING, &pending) == 0
                && pending == 0, "pending initially 0");

    /* 模拟中断通知 */
    mk_gpio_chip_intr_notify(&mock_chip, 5);
    mk_gpio_chip_intr_notify(&mock_chip, 8);

    pending = 0;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_INTR_GET_PENDING, &pending) == 0,
                "GET_PENDING");
    TEST_ASSERT(pending == (GPIO_PIN_MASK(5) | GPIO_PIN_MASK(8)),
                "pending mask");

    /* 读后应清零 */
    pending = 0;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_INTR_GET_PENDING, &pending) == 0
                && pending == 0, "pending cleared after read");

    TEST_ASSERT(mock_chip.intr_pending == 0, "intr_pending cleared");
    return 0;
}

static int test_gpio_intr_poll(void)
{
    mk_chardev_t *dev;
    int revents;

    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    /* 无中断时 POLLIN 不应就绪 */
    revents = mk_chardev_poll(dev, POLLIN);
    TEST_ASSERT((revents & POLLIN) == 0, "no POLLIN without intr");

    /* 有中断时 POLLIN 应就绪 */
    mk_gpio_chip_intr_notify(&mock_chip, 0);
    revents = mk_chardev_poll(dev, POLLIN);
    TEST_ASSERT((revents & POLLIN) != 0, "POLLIN with intr pending");

    /* POLLOUT 始终就绪 */
    revents = mk_chardev_poll(dev, POLLOUT);
    TEST_ASSERT((revents & POLLOUT) != 0, "POLLOUT always ready");

    /* 读中断后 POLLIN 不再就绪 */
    mock_chip.intr_pending = 0;
    revents = mk_chardev_poll(dev, POLLIN);
    TEST_ASSERT((revents & POLLIN) == 0, "POLLIN not ready after clear");

    return 0;
}

static int test_gpio_intr_bad_pin(void)
{
    mk_chardev_t *dev;
    mk_gpio_intr_config_t icfg;
    uint8_t pin;

    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    icfg.pin = 16; icfg.trigger = GPIO_INTR_TRIG_RISING;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_INTR_ENABLE, &icfg) == -EINVAL,
                "INTR_ENABLE pin>=16 -> -EINVAL");

    icfg.pin = 0; icfg.trigger = 4; /* 非法触发类型 */
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_INTR_ENABLE, &icfg) == -EINVAL,
                "INTR_ENABLE bad trigger -> -EINVAL");

    pin = 16;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_INTR_DISABLE, &pin) == -EINVAL,
                "INTR_DISABLE pin>=16 -> -EINVAL");

    return 0;
}

static int test_gpio_intr_null_arg(void)
{
    mk_chardev_t *dev;
    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_INTR_ENABLE, NULL) == -EINVAL,
                "INTR_ENABLE NULL arg");
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_INTR_DISABLE, NULL) == -EINVAL,
                "INTR_DISABLE NULL arg");
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_INTR_GET_PENDING, NULL) == -EINVAL,
                "GET_PENDING NULL arg");
    return 0;
}

static int test_gpio_intr_notify_bad_param(void)
{
    /* mk_gpio_chip_intr_notify: NULL chip 和 pin>=16 */
    TEST_ASSERT(mk_gpio_chip_intr_notify(NULL, 0) == FALSE, "notify NULL chip");
    mock_chip_ensure_registered();
    mock_chip_reset();
    TEST_ASSERT(mk_gpio_chip_intr_notify(&mock_chip, 16) == FALSE,
                "notify pin>=16");
    return 0;
}

/* ================================================================
 * 测试用例 — 非法参数/边界条件
 * ================================================================ */

static int test_gpio_ioctl_bad_pin(void)
{
    mk_chardev_t *dev;
    mk_gpio_pin_value_t pv;
    uint8_t pin;
    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    pv.pin = 16; pv.value = 1;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_WRITE_PIN, &pv) == -EINVAL,
                "WRITE_PIN pin>=16");
    pv.pin = 16;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_READ_PIN, &pv) == -EINVAL,
                "READ_PIN pin>=16");
    pin = 16;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_TOGGLE_PIN, &pin) == -EINVAL,
                "TOGGLE_PIN pin>=16");
    return 0;
}

static int test_gpio_ioctl_null_arg(void)
{
    mk_chardev_t *dev;
    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_SET_PIN_CONFIG, NULL) == -EINVAL,
                "SET_PIN_CONFIG NULL");
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_GET_PIN_CONFIG, NULL) == -EINVAL,
                "GET_PIN_CONFIG NULL");
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_WRITE_PIN, NULL) == -EINVAL,
                "WRITE_PIN NULL");
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_READ_PIN, NULL) == -EINVAL,
                "READ_PIN NULL");
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_TOGGLE_PIN, NULL) == -EINVAL,
                "TOGGLE_PIN NULL");
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_WRITE_PORT, NULL) == -EINVAL,
                "WRITE_PORT NULL");
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_READ_PORT, NULL) == -EINVAL,
                "READ_PORT NULL");
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_SET_FAST, NULL) == -EINVAL,
                "SET_FAST NULL");
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_GET_FAST, NULL) == -EINVAL,
                "GET_FAST NULL");
    return 0;
}

static int test_gpio_ioctl_unknown_cmd(void)
{
    mk_chardev_t *dev;
    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");
    TEST_ASSERT(mk_chardev_ioctl(dev, 0xFF, NULL) == -ENOSYS, "unknown cmd");
    return 0;
}

static int test_gpio_default_pin_config(void)
{
    mk_chardev_t *dev;
    mk_gpio_pin_config_t cfg;
    mock_chip_ensure_registered();
    mock_chip_reset();
    dev = mk_chardev_find("test_gpio0");

    cfg.pin = 0;
    TEST_ASSERT(mk_chardev_ioctl(dev, MK_GPIO_IOC_GET_PIN_CONFIG, &cfg) == 0,
                "GET default");
    TEST_ASSERT(cfg.mode == 0x00, "default mode=IN");
    TEST_ASSERT(cfg.speed == 0x00, "default speed=2MHz");
    TEST_ASSERT(cfg.pupd == 0x00, "default pupd=NOPULL");
    return 0;
}

/* ================================================================
 * 测试套件定义
 * ================================================================ */

static test_case_t gpio_tests[] = {
    {"chip_register_find",      test_gpio_chip_register_find},
    {"duplicate_reject",        test_gpio_duplicate_reject},
    {"register_null",           test_gpio_register_null},
    {"chardev_integration",     test_gpio_chardev_integration},
    {"set_get_pin_config",      test_gpio_ioctl_set_get_pin_config},
    {"config_validation",       test_gpio_ioctl_config_validation},
    {"write_read_pin",          test_gpio_ioctl_write_read_pin},
    {"toggle_pin",              test_gpio_ioctl_toggle_pin},
    {"write_read_port_ioctl",   test_gpio_ioctl_write_read_port},
    {"chardev_write_read_port", test_gpio_chardev_write_read_port},
    {"fast_mode_set_get",       test_gpio_ioctl_fast_mode},
    {"fast_mode_write",         test_gpio_fast_mode_write},
    {"fast_bad_value",          test_gpio_fast_bad_value},
    {"intr_enable_disable",     test_gpio_intr_enable_disable},
    {"intr_get_pending",        test_gpio_intr_get_pending},
    {"intr_poll",               test_gpio_intr_poll},
    {"intr_bad_pin",            test_gpio_intr_bad_pin},
    {"intr_null_arg",           test_gpio_intr_null_arg},
    {"intr_notify_bad_param",   test_gpio_intr_notify_bad_param},
    {"bad_pin",                 test_gpio_ioctl_bad_pin},
    {"null_arg",                test_gpio_ioctl_null_arg},
    {"unknown_cmd",             test_gpio_ioctl_unknown_cmd},
    {"default_pin_config",      test_gpio_default_pin_config},
};

test_suite_t gpio_test_suite = {
    .name  = "gpio",
    .tests = gpio_tests,
    .count = ARRARY_LEN(gpio_tests),
};
