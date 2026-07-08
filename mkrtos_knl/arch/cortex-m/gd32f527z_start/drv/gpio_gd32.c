/*
 * gpio_gd32.c — GD32F5xx (GD32F527) GPIO port driver
 */
#define MK_HT_COMPAT  gd_gd32_gpio
#include "htree/mk_hardtree_driver.h"
#include <gd32f527.h>
#include <types.h>
#include <gpio_core.h>
#include <auto_call.h>
#include <err.h>

#if IS_ENABLED(CONFIG_DRV_GPIO_GD32)

static const uint32_t gd32_port_rcu[] = {
    RCU_GPIOA, RCU_GPIOB, RCU_GPIOC,
    RCU_GPIOD, RCU_GPIOE, RCU_GPIOF,
    RCU_GPIOG, RCU_GPIOH, RCU_GPIOI,
};

#define GD32_GPIO_MAX_PORTS  MK_HT_DRIVER_NUM()

static int gd32_gpio_init_one(mk_gpio_chip_t *chip, uint8_t port_idx,
                              const char *name, void *hw_base)
{
    chip->chip_id  = port_idx;
    chip->name     = name;
    chip->hw_base  = hw_base;
    chip->flags    = 0;
    return 0;
}

/*
 * GD32 GPIO API: gpio_mode_set(gport, mode, pull_up_down, pin)
 *   mode:    GPIO_MODE_INPUT/OUTPUT/AF/ANALOG
 *   pull:    GPIO_PUPD_NONE/PULLUP/PULLDOWN
 * speed:      GPIO_OSPEED_LEVEL0(2MHz)/LEVEL1(10MHz)/LEVEL2(50MHz)/LEVEL3(MAX)
 */
static void gd32_configure_pin_hw(uint32_t gport, uint8_t pin,
                                  const mk_gpio_pin_config_t *cfg)
{
    uint32_t mode, pull;
    uint32_t speed;
    uint8_t otype;

    switch (cfg->mode) {
    case 1:  mode = GPIO_MODE_OUTPUT;  break;
    case 2:  mode = GPIO_MODE_AF;      break;
    case 3:  mode = GPIO_MODE_ANALOG;  break;
    case 0:
    default: mode = GPIO_MODE_INPUT;   break;
    }

    switch (cfg->pupd) {
    case 1: pull = GPIO_PUPD_PULLUP;   break;
    case 2: pull = GPIO_PUPD_PULLDOWN; break;
    default: pull = GPIO_PUPD_NONE;     break;
    }

    switch (cfg->speed) {
    case 0:  speed = GPIO_OSPEED_LEVEL0; break; /* 2MHz */
    case 1:  speed = GPIO_OSPEED_LEVEL1; break; /* 10MHz */
    case 2:  speed = GPIO_OSPEED_LEVEL2; break; /* 50MHz */
    default: speed = GPIO_OSPEED_LEVEL3; break; /* MAX */
    }

    otype = (cfg->otype == 1) ? GPIO_OTYPE_OD : GPIO_OTYPE_PP;

    gpio_mode_set(gport, mode, pull, (uint32_t)pin);
    gpio_output_options_set(gport, otype, speed, (uint32_t)pin);

    if (cfg->mode == 2 && cfg->af <= 15)
        gpio_af_set(gport, (uint32_t)cfg->af, (uint32_t)pin);
}

static int gd32_init(mk_gpio_chip_t *chip)
{
    if (chip->chip_id >= sizeof(gd32_port_rcu)/sizeof(gd32_port_rcu[0]))
        return -EINVAL;
    rcu_periph_clock_enable(gd32_port_rcu[chip->chip_id]);
    return 0;
}

static void gd32_deinit(mk_gpio_chip_t *chip) { (void)chip; }

static int gd32_configure_pin(mk_gpio_chip_t *chip, const mk_gpio_pin_config_t *cfg)
{
    gd32_configure_pin_hw((uint32_t)(uintptr_t)chip->hw_base, cfg->pin, cfg);
    return 0;
}

static int gd32_write_pin(mk_gpio_chip_t *chip, uint8_t pin, uint8_t value)
{
    gpio_bit_write((uint32_t)(uintptr_t)chip->hw_base, (uint32_t)pin,
                   value ? SET : RESET);
    return 0;
}

static int gd32_read_pin(mk_gpio_chip_t *chip, uint8_t pin, uint8_t *value)
{
    *value = (gpio_input_bit_get((uint32_t)(uintptr_t)chip->hw_base, (uint32_t)pin) == SET) ? 1U : 0U;
    return 0;
}

static int gd32_toggle_pin(mk_gpio_chip_t *chip, uint8_t pin)
{
    gpio_bit_toggle((uint32_t)(uintptr_t)chip->hw_base, (uint32_t)pin);
    return 0;
}

static int gd32_write_port(mk_gpio_chip_t *chip, uint16_t value)
{
    gpio_port_write((uint32_t)(uintptr_t)chip->hw_base, value);
    return 0;
}

static int gd32_read_port(mk_gpio_chip_t *chip, uint16_t *value)
{
    *value = (uint16_t)gpio_input_port_get((uint32_t)(uintptr_t)chip->hw_base);
    return 0;
}

static int gd32_intr_enable(mk_gpio_chip_t *chip, uint8_t pin, uint8_t trigger) { return -ENOTSUP; }
static int gd32_intr_disable(mk_gpio_chip_t *chip, uint8_t pin) { return -ENOTSUP; }
static int gd32_set_fast_mode(mk_gpio_chip_t *chip, int enabled) { return 0; }

static const mk_gpio_chip_ops_t gd32_gpio_ops = {
    .init = gd32_init, .deinit = gd32_deinit,
    .configure_pin = gd32_configure_pin,
    .write_pin = gd32_write_pin, .read_pin = gd32_read_pin,
    .toggle_pin = gd32_toggle_pin, .write_port = gd32_write_port,
    .read_port = gd32_read_port,
    .intr_enable = gd32_intr_enable, .intr_disable = gd32_intr_disable,
    .set_fast_mode = gd32_set_fast_mode,
};

#define MK_GPIO_CHIP_DECLARE(_id) static mk_gpio_chip_t MK_CAT(gpio_chip_, _id);
MK_HT_DRIVER_FOREACH(MK_GPIO_CHIP_DECLARE);

static void gpio_gd32_init(void)
{
#define MK_GPIO_REG_ONE(_id) do { \
    mk_gpio_chip_t *c = &MK_CAT(gpio_chip_, _id); \
    c->ops = &gd32_gpio_ops; \
    gd32_gpio_init_one(c, _id, MK_HT_DRIVER_PROP(_id, label), \
        (void*)(uintptr_t)MK_HT_DRIVER_PROP_ELEM(_id, reg,0,0)); \
    mk_gpio_chip_register(c); \
} while(0)
    MK_HT_DRIVER_FOREACH(MK_GPIO_REG_ONE);
}
MK_INIT_HIGH_HAD(gpio_gd32_init);

#endif
