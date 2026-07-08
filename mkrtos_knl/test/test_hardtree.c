/**
 * @file test_hardtree.c
 * @author ATShining (1358745329@qq.com)
 * @brief HardTree 设备树编译时宏系统 — 内核测试套件
 * @version 0.1
 * @date 2026-07-08
 *
 * @copyright Copyright (c) 2026
 *
 * 编译时断言 (#if/#error) 验证设备树生成的宏数据库，
 * 运行时测试验证字符串属性和 phandle 嵌套解析。
 */
#include <test.h>
#include <string.h>

/* HardTree — 仅用 MK_HT_INST/MK_HT_NODE_*, 无需 driver 宏 */
#include "htree/mk_hardtree.h"

/* ================================================================
 * 编译时断言 — 编译失败即测试失败
 * ================================================================ */

/* 实例计数 */
#if MK_HT_INST_NUM(st_stm32_gpio) != 9
#error "hardtree: GPIO count != 9"
#endif
#if MK_HT_INST_NUM(st_stm32_usart) != 3
#error "hardtree: USART count != 3"
#endif
#if MK_HT_INST_NUM(st_stm32_i2c) != 1
#error "hardtree: I2C count != 1"
#endif
#if MK_HT_INST_NUM(st_stm32_spi) != 2
#error "hardtree: SPI count != 2"
#endif
#if MK_HT_INST_NUM(goodix_gt911) != 1
#error "hardtree: gt911 count != 1"
#endif
#if MK_HT_INST_NUM(solomon_ssd0323) != 1
#error "hardtree: ssd0323 count != 1"
#endif
#if MK_HT_INST_NUM(winbond_w25qxx) != 1
#error "hardtree: w25qxx count != 1"
#endif
#if MK_HT_INST_NUM(st_stm32_rtc) != 1
#error "hardtree: RTC count != 1"
#endif
#if MK_HT_INST_NUM(st_stm32_flash) != 1
#error "hardtree: Flash count != 1"
#endif
#if MK_HT_INST_NUM(stellaris_enet) != 1
#error "hardtree: ENET count != 1"
#endif

/* 寄存器基址 */
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_gpio, 0), reg, 0, 0) != 0x40020000
#error "hardtree: GPIOA base mismatch"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_gpio, 8), reg, 0, 0) != 0x40022000
#error "hardtree: GPIOI base mismatch"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_usart, 0), reg, 0, 0) != 0x40011000
#error "hardtree: USART1 base mismatch"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_i2c, 0), reg, 0, 0) != 0x40005400
#error "hardtree: I2C1 base mismatch"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_spi, 0), reg, 0, 0) != 0x40013000
#error "hardtree: SPI1 base mismatch"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_rtc, 0), reg, 0, 0) != 0x40002800
#error "hardtree: RTC base mismatch"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_flash, 0), reg, 0, 0) != 0x08000000
#error "hardtree: Flash base mismatch"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(stellaris_enet, 0), reg, 0, 0) != 0x40028000
#error "hardtree: ENET base mismatch"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(stellaris_enet, 0), irq, 0, 0) != 61
#error "hardtree: ENET IRQ mismatch"
#endif

/* GPIO 属性验证 */
#if MK_HT_NODE_HAS_PROP(MK_HT_INST(st_stm32_gpio, 0), label)
/* label 是字符串属性，MK_HT_NODE_PROP 返回字符串字面量 */
#if !MK_HT_NODE_HAS_PROP(MK_HT_INST(st_stm32_gpio, 0), label)
#error "hardtree: GPIOA missing label"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_gpio, 0), ngpios, 0, 0) != 16
#error "hardtree: GPIOA ngpios != 16"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_gpio, 0), port_source, 0, 0) != 0
#error "hardtree: GPIOA port-source != 0"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_gpio, 8), port_source, 0, 0) != 8
#error "hardtree: GPIOI port-source != 8"
#endif
#endif /* MK_HT_NODE_HAS_PROP */

/* 设备树属性标志 */
#define __HT_TX0 MK_HT_NODE_HAS_PROP(MK_HT_INST(st_stm32_usart, 0), interrupt_tx)
#if !__HT_TX0
#error "hardtree: USART1 missing interrupt-tx"
#endif

/* 外设配置参数验证 */
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_usart, 0), current_speed, 0, 0) != 115200
#error "hardtree: USART1 current-speed != 115200"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_usart, 0), rx_buf_size, 0, 0) != 256
#error "hardtree: USART1 rx-buf-size != 256"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_usart, 0), tx_buf_size, 0, 0) != 256
#error "hardtree: USART1 tx-buf-size != 256"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_i2c, 0), clock_frequency, 0, 0) != 100000
#error "hardtree: I2C1 clock-frequency != 100000"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_spi, 0), spi_max_frequency, 0, 0) != 4000000
#error "hardtree: SPI1 spi-max-frequency != 4000000"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(st_stm32_spi, 0), rx_buf_size, 0, 0) != 256
#error "hardtree: SPI1 rx-buf-size != 256"
#endif
#if MK_HT_NODE_PROP_ELEM(MK_HT_INST(winbond_w25qxx, 0), size, 0, 0) != 8388608
#error "hardtree: w25qxx size != 8MB"
#endif

/* GT911 interrupt-mode 默认关闭 */

/* ================================================================
 * 便捷节点宏
 * ================================================================ */

#define NG(i)   MK_HT_INST(st_stm32_gpio, i)
#define NU(i)   MK_HT_INST(st_stm32_usart, i)
#define NI(i)   MK_HT_INST(st_stm32_i2c, i)
#define NS(i)   MK_HT_INST(st_stm32_spi, i)
#define NGT     MK_HT_INST(goodix_gt911, 0)
#define NSSD    MK_HT_INST(solomon_ssd0323, 0)
#define NW25    MK_HT_INST(winbond_w25qxx, 0)

/* ================================================================
 * 运行时测试用例
 * ================================================================ */

/** GPIO 标签字符串 */
static int test_gpio_labels(void)
{
    TEST_ASSERT(strcmp(MK_HT_NODE_PROP(NG(0), label), "gpioA") == 0,
                "GPIO[0] label");
    TEST_ASSERT(strcmp(MK_HT_NODE_PROP(NG(4), label), "gpioE") == 0,
                "GPIO[4] label");
    TEST_ASSERT(strcmp(MK_HT_NODE_PROP(NG(8), label), "gpioI") == 0,
                "GPIO[8] label");
    return 0;
}

/** GPIO 数值属性 */
static int test_gpio_props(void)
{
    TEST_ASSERT(MK_HT_NODE_PROP_ELEM(NG(0), reg, 0, 0) == 0x40020000,
                "GPIO[0] reg");
    TEST_ASSERT(MK_HT_NODE_PROP_ELEM(NG(0), ngpios, 0, 0) == 16,
                "GPIO[0] ngpios");
    return 0;
}

/**
 * @brief USART pinctrl phandle 嵌套解析
 *
 * pinctrl-0 = <&gpioa 9 7 &gpioa 10 7>
 * [0]=phandle→gpioa, port_source→0x00
 * [1]=pin=9, [2]=af=7
 */
static int test_usart_pinctrl(void)
{
    int chip = (int)MK_HT_NODE_PROP_ELEM(
                   MK_HT_NODE_PROP_ELEM(NU(0), pinctrl_0, 0, 0),
                   port_source, 0, 0);
    int pin  = (int)MK_HT_NODE_PROP_ELEM(NU(0), pinctrl_0, 0, 1);
    int af   = (int)MK_HT_NODE_PROP_ELEM(NU(0), pinctrl_0, 0, 2);

    TEST_ASSERT(chip == 0, "USART TX chip_id (GPIOA)");
    TEST_ASSERT(pin  == 9, "USART TX pin");
    TEST_ASSERT(af   == 7, "USART TX af");
    return 0;
}

/** I2C pinctrl: SCL/SDA */
static int test_i2c_pinctrl(void)
{
    int scl_chip = (int)MK_HT_NODE_PROP_ELEM(
                       MK_HT_NODE_PROP_ELEM(NI(0), pinctrl_0, 0, 0),
                       port_source, 0, 0);
    int scl_pin  = (int)MK_HT_NODE_PROP_ELEM(NI(0), pinctrl_0, 0, 1);
    int sda_pin  = (int)MK_HT_NODE_PROP_ELEM(NI(0), pinctrl_0, 0, 4);

    TEST_ASSERT(scl_chip == 1, "I2C SCL chip_id (GPIOB)");
    TEST_ASSERT(scl_pin  == 6, "I2C SCL pin");
    TEST_ASSERT(sda_pin  == 7, "I2C SDA pin");
    return 0;
}

/** SPI 第一个 pin (NSS) */
static int test_spi_pinctrl(void)
{
    int chip = (int)MK_HT_NODE_PROP_ELEM(
                   MK_HT_NODE_PROP_ELEM(NS(0), pinctrl_0, 0, 0),
                   port_source, 0, 0);
    int pin  = (int)MK_HT_NODE_PROP_ELEM(NS(0), pinctrl_0, 0, 1);

    TEST_ASSERT(chip == 0, "SPI NSS chip_id (GPIOA)");
    TEST_ASSERT(pin  == 4, "SPI NSS pin");
    return 0;
}

/** 外设总线名 (字符串属性) */
static int test_periph_bus(void)
{
    TEST_ASSERT(strcmp(MK_HT_NODE_PROP(NGT,  bus), "i2c0") == 0, "gt911 bus");
    TEST_ASSERT(strcmp(MK_HT_NODE_PROP(NSSD, bus), "spi0") == 0, "ssd0323 bus");
    TEST_ASSERT(strcmp(MK_HT_NODE_PROP(NW25, bus), "spi1") == 0, "w25qxx bus");
    return 0;
}

/** 外设 I2C 地址 */
static int test_periph_addr(void)
{
    TEST_ASSERT(MK_HT_NODE_PROP_ELEM(NGT, reg, 0, 0) == 0x5D,
                "gt911 I2C addr");
    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t hardtree_tests[] = {
    { "gpio_labels",        test_gpio_labels        },
    { "gpio_props",         test_gpio_props         },
    { "usart_pinctrl",      test_usart_pinctrl      },
    { "i2c_pinctrl",        test_i2c_pinctrl        },
    { "spi_pinctrl",        test_spi_pinctrl        },
    { "periph_bus",         test_periph_bus         },
    { "periph_addr",        test_periph_addr        },
};

test_suite_t hardtree_test_suite = {
    .name  = "hardtree",
    .tests = hardtree_tests,
    .count = ARRARY_LEN(hardtree_tests),
};
