/**
 * @file ssd0323.c
 * @author ATShining (1358745329@qq.com)
 * @brief SSD0323 OLED 显示驱动 — netduino2 (SPI1 + GPIOD pin 10)
 * @version 0.1
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2024-2026
 *
 * 硬件连接 (QEMU netduino2):
 *   SCLK  → SPI1 SCK
 *   MOSI  → SPI1 MOSI
 *   CS#   → SPI1 NSS (由 SPI 框架管理)
 *   D/C#  → GPIOD pin 10 (LOW=命令, HIGH=数据)
 *
 * 显示规格:
 *   分辨率: 128×64 像素
 *   色深:   4-bit 灰度 (每字节 2 像素)
 *   帧缓冲: 4096 字节 (128×64/2)
 */
#include <disp_core.h>
#include <spi_core.h>

/* HardTree */
#define MK_HT_COMPAT  solomon_ssd0323
#include "htree/mk_hardtree.h"
#include "htree/mk_hardtree_driver.h"
#define SSD0323_NODE  MK_HT_INST(solomon_ssd0323, 0)
#include <gpio_core.h>
#include "stm32f2xx_spi.h"
#include "stm32f2xx_gpio.h"
#include <auto_call.h>
#include <err.h>
#include <string.h>

#if IS_ENABLED(CONFIG_DRV_SSD0323)

/* ================================================================
 * 静态分配
 * ================================================================ */

/** SSD0323 帧缓冲 (128×64 / 2 = 4096 字节) */
static uint8_t ssd0323_fb[4096];

/* 缓存的 SPI/GPIO 指针 (init 时填充) */
static mk_spi_bus_t   *ssd0323_spi   = NULL;
static mk_gpio_chip_t *ssd0323_gpio = NULL;

/* ================================================================
 * 底层硬件操作
 * ================================================================ */

/**
 * @brief 发送命令字节 (D/C# = LOW)
 * @return 0 成功，负值失败
 */
static int ssd0323_write_cmd(uint8_t cmd)
{
    int ret;

    /* D/C# = LOW (命令模式) */
    ret = ssd0323_gpio->ops->write_pin(ssd0323_gpio, 10, 0);
    if (ret < 0) return ret;

    ret = mk_spi_transfer(ssd0323_spi, &cmd, NULL, 1, 0);
    return (ret > 0) ? 0 : ret;
}

/**
 * @brief 发送数据字节序列 (D/C# = HIGH)
 * @return 0 成功，负值失败
 */
static int ssd0323_write_data(const uint8_t *data, size_t len)
{
    int ret;

    /* D/C# = HIGH (数据模式) */
    ret = ssd0323_gpio->ops->write_pin(ssd0323_gpio, 10, 1);
    if (ret < 0) return ret;

    ret = mk_spi_transfer(ssd0323_spi, data, NULL, len, 0);
    return (ret > 0) ? 0 : ret;
}

/**
 * @brief 设置列地址窗口
 *
 * SSD0323 列地址为 0-63 (每列对应 2 像素)。
 * @return 0 成功，负值失败
 */
static int ssd0323_set_column(uint8_t start, uint8_t end)
{
    uint8_t seq[3] = { 0x15, start, end };
    int ret;

    ret = ssd0323_gpio->ops->write_pin(ssd0323_gpio, 10, 0);
    if (ret < 0) return ret;

    ret = mk_spi_transfer(ssd0323_spi, seq, NULL, 3, 0);
    return (ret > 0) ? 0 : ret;
}

/**
 * @brief 设置行地址窗口
 *
 * SSD0323 行地址为 0-63。
 * @return 0 成功，负值失败
 */
static int ssd0323_set_row(uint8_t start, uint8_t end)
{
    uint8_t seq[3] = { 0x75, start, end };
    int ret;

    ret = ssd0323_gpio->ops->write_pin(ssd0323_gpio, 10, 0);
    if (ret < 0) return ret;

    ret = mk_spi_transfer(ssd0323_spi, seq, NULL, 3, 0);
    return (ret > 0) ? 0 : ret;
}

/* ================================================================
 * 驱动操作接口实现
 * ================================================================ */

static int ssd0323_init(mk_disp_dev_t *dev)
{
    (void)dev;

    if (!ssd0323_spi || !ssd0323_gpio)
    {
        return -ENODEV;
    }

    /* 发送 OLED 初始化序列 */
    ssd0323_write_cmd(0xAE);  /* 显示关闭 */
    ssd0323_write_cmd(0x15);  /* 设置列地址 */
    ssd0323_write_cmd(0);
    ssd0323_write_cmd(63);    /* 列 0–63 */
    ssd0323_write_cmd(0x75);  /* 设置行地址 */
    ssd0323_write_cmd(0);
    ssd0323_write_cmd(63);    /* 行 0–63 */
    ssd0323_write_cmd(0xA0);  /* 设置重映射 */
    ssd0323_write_cmd(0x52);  /* remap 值 */
    ssd0323_write_cmd(0x81);  /* 设置对比度 */
    ssd0323_write_cmd(128);   /* 对比度值 (0-255) */
    ssd0323_write_cmd(0xAF);  /* 显示开启 */

    return 0;
}

static void ssd0323_deinit(mk_disp_dev_t *dev)
{
    (void)dev;
    /* 无资源需要释放 */
}

/**
 * @brief 设置单个像素 (4bpp 灰度)
 *
 * 128×64 帧缓冲，每字节 2 像素，高 nibble 在先。
 */
static void ssd0323_set_pixel(uint8_t *fb, int16_t x, int16_t y, uint8_t val)
{
    uint32_t idx;
    if (x < 0 || x >= 128 || y < 0 || y >= 64) return;
    idx = (uint32_t)y * 64 + (uint32_t)x / 2;
    if (x & 1)
        fb[idx] = (fb[idx] & 0xF0) | (val & 0x0F);
    else
        fb[idx] = (fb[idx] & 0x0F) | ((val & 0x0F) << 4);
}

/**
 * @brief 绘制填充圆
 */
static void ssd0323_fill_circle(uint8_t *fb, int16_t cx, int16_t cy,
                                 int16_t r, uint8_t val)
{
    int16_t x, y;
    for (y = -r; y <= r; y++)
    {
        for (x = -r; x <= r; x++)
        {
            if (x * x + y * y <= r * r)
                ssd0323_set_pixel(fb, cx + x, cy + y, val);
        }
    }
}

/**
 * @brief 绘制椭圆轨道 (固定厚度 2 像素)
 */
static void ssd0323_draw_orbit(uint8_t *fb, int16_t cx, int16_t cy,
                                int16_t a, int16_t b, int16_t cos_t, int16_t sin_t,
                                uint8_t val)
{
    int16_t px, py;
    int32_t a2 = (int32_t)a * a;
    int32_t b2 = (int32_t)b * b;

    for (py = -b - 2; py <= b + 2; py++)
    {
        for (px = -a - 2; px <= a + 2; px++)
        {
            /* 逆旋转: 回到椭圆坐标系 */
            int32_t rx = (int32_t)px * cos_t  + (int32_t)py * sin_t;
            int32_t ry = (int32_t)py * cos_t  - (int32_t)px * sin_t;

            /* 椭圆厚度判定: |b²*rx² + a²*ry² - a²*b²| < threshold */
            int32_t dist = b2 * (rx * rx >> 16) + a2 * (ry * ry >> 16);
            int32_t target = a2 * b2;
            int32_t diff = dist - target;
            if (diff < 0) diff = -diff;
            /* 1 像素厚度的轨道 */
            if (diff < (int32_t)(a + b) * 60000)
                ssd0323_set_pixel(fb, cx + px, cy + py, val);
        }
    }
}

/* 8.8 定点三角: cos60=0.5*256=128, sin60=0.866*256=222 */
#define COS60  128
#define SIN60  222
/* cos120=-0.5*256=-128, sin120=0.866*256=222 */
#define COS120 (-128)
#define SIN120 222

/**
 * @brief 绘制原子核模型演示图案
 *
 * 中心原子核 (3 个核子) + 3 条椭圆轨道 + 3 个电子。
 */
static void ssd0323_draw_demo(uint8_t *fb)
{
    int16_t cx = 64, cy = 31;
    int16_t i;

    /* 1. 清屏为黑色 */
    for (i = 0; i < 4096; i++) fb[i] = 0x00;

    /* 2. 绘制 3 条椭圆轨道 (60° 间隔) */
    ssd0323_draw_orbit(fb, cx, cy, 50, 22, 256, 0,   0x08);  /* 水平 */
    ssd0323_draw_orbit(fb, cx, cy, 48, 20, COS60, SIN60, 0x08);  /* +60° */
    ssd0323_draw_orbit(fb, cx, cy, 48, 20, COS120, SIN120, 0x08); /* +120° */

    /* 3. 原子核 - 3 个重叠核子 */
    ssd0323_fill_circle(fb, cx - 5, cy,     5, 0x0F);  /* 左质子 */
    ssd0323_fill_circle(fb, cx + 5, cy,     5, 0x0F);  /* 右中子 */
    ssd0323_fill_circle(fb, cx,     cy - 4, 5, 0x0F);  /* 上质子 */
    /* 核子高光 */
    ssd0323_fill_circle(fb, cx - 5, cy - 1, 3, 0x0C);
    ssd0323_fill_circle(fb, cx + 5, cy - 1, 3, 0x0C);
    ssd0323_fill_circle(fb, cx,     cy - 4, 2, 0x0C);

    /* 4. 3 个电子 (实心小圆) - 在不同轨道角度 */
    /* 轨道 1 (水平), 电子在 ~30°: x=50*cos30≈43, y=22*sin30≈11 */
    ssd0323_fill_circle(fb, cx + 43, cy + 11, 3, 0x0F);
    /* 轨道 2 (+60°), 电子在 ~150°: 相对该轨道中心偏移 */
    ssd0323_fill_circle(fb, cx - 35, cy - 8,  3, 0x0F);
    /* 轨道 3 (+120°), 电子在 ~270°: 相对该轨道中心偏移 */
    ssd0323_fill_circle(fb, cx + 3,  cy + 20, 3, 0x0F);
}

/**
 * @brief 将帧缓冲刷新到 OLED
 *
 * @param dev  显示设备
 * @param rect 脏矩形 (NULL=全屏, 非NULL=增量)
 */
static int ssd0323_flush(mk_disp_dev_t *dev, const mk_disp_rect_t *rect)
{
    uint8_t  col_start, col_end;
    uint8_t  row_start, row_end;
    uint8_t  y;
    int      ret;

    if (!rect)
    {
        /* 全屏刷新：一次性设置窗口并发送全部 4096 字节 */
        ret = ssd0323_set_column(0, 63);
        if (ret < 0) return ret;
        ret = ssd0323_set_row(0, 63);
        if (ret < 0) return ret;
        return ssd0323_write_data(dev->fb, 4096);
    }

    /* 增量刷新：仅发送脏矩形区域 */
    col_start = rect->x1 / 2;  /* 像素 → 列 (每列 2 像素) */
    col_end   = rect->x2 / 2;
    row_start = (uint8_t)rect->y1;
    row_end   = (uint8_t)rect->y2;

    /* 逐行设置窗口并发送数据 */
    for (y = row_start; y <= row_end; y++)
    {
        ret = ssd0323_set_column(col_start, col_end);
        if (ret < 0) return ret;
        ret = ssd0323_set_row(y, y);
        if (ret < 0) return ret;

        /* 发送该行数据: row y, columns col_start..col_end */
        uint8_t *row_data = dev->fb + (uint32_t)y * 64 + col_start;
        size_t   row_len  = (size_t)(col_end - col_start + 1);

        ret = ssd0323_write_data(row_data, row_len);
        if (ret < 0) return ret;
    }

    return 0;
}

static const mk_disp_ops_t ssd0323_ops = {
    .init   = ssd0323_init,
    .deinit = ssd0323_deinit,
    .flush  = ssd0323_flush,
};

/* ================================================================
 * 设备实例
 * ================================================================ */

static mk_disp_dev_t ssd0323_dev = {
    .name = "fb0",
    .fb   = ssd0323_fb,
    .info = {
        .width   = 128,
        .height  = 64,
        .bpp     = 4,
        .fb_size = 4096,
    },
    .ops  = &ssd0323_ops,
};

/* ================================================================
 * 自动初始化
 * ================================================================ */

/**
 * @brief SSD0323 驱动初始化
 *
 * 查找 SPI1 和 GPIOD，初始化硬件，配置通信接口，
 * 注册显示设备，执行 OLED 初始化序列并绘制开机画面。
 *
 * 优先级 104 (MK_INIT_ONBOOT) — 晚于 GPIO/SPI 驱动注册 (103)，
 * 确保 mk_spi_bus_find_by_name / gpio_chip_find_by_name 能找到对应设备。
 */
static void ssd0323_drv_init(void)
{
    int ret;

    /* 1. 查找 SPI1 总线 */
    ssd0323_spi = mk_spi_bus_find_by_name(MK_HT_NODE_PROP(SSD0323_NODE, bus));
    if (!ssd0323_spi)
    {
        return; /* SPI1 未注册 (spi_stm32_init 尚未执行或 SPI1 未使能) */
    }

    /* 2. 查找 GPIOD 芯片 */
    ssd0323_gpio = mk_gpio_chip_find((int)MK_HT_NODE_PROP_ELEM(\
            MK_HT_NODE_PROP_ELEM(SSD0323_NODE, dc_gpios, 0, 0), port_source, 0, 0));
    if (!ssd0323_gpio)
    {
        return; /* GPIOD 未注册 (gpio_stm32_init 尚未执行或 GPIOD 未使能) */
    }

    /* 3. 初始化 SPI1 硬件 (使能时钟、配置 GPIO 引脚、使能 SPI 外设) */
    if (ssd0323_spi->ops->init)
    {
        ret = ssd0323_spi->ops->init(ssd0323_spi);
        if (ret < 0)
        {
            return;
        }
    }

    /* 4. 配置 SPI1 为 SSD0323 所需参数 (主模式, 8-bit, CPOL=Low, CPHA=1Edge, MSB, Soft NSS) */
    {
        mk_spi_config_t spi_cfg = {
            .mode      = SPI_Mode_Master,
            .direction = SPI_Direction_2Lines_FullDuplex,
            .data_size = SPI_DataSize_8b,
            .cpol      = SPI_CPOL_Low,
            .cpha      = SPI_CPHA_1Edge,
            .first_bit = SPI_FirstBit_MSB,
            .prescaler = SPI_BaudRatePrescaler_256,
            .nss       = SPI_NSS_Soft,
            .crc_poly  = 0,
        };
        ret = ssd0323_spi->ops->configure(ssd0323_spi, &spi_cfg);
        if (ret < 0)
        {
            return;
        }
    }

    /* 5. 配置 GPIOD pin 10 为推挽输出 (OLED D/C# 控制线) */
    {
        mk_gpio_pin_config_t pin_cfg = {
            .pin   = (uint8_t)MK_HT_NODE_PROP_ELEM(SSD0323_NODE, dc_gpios, 0, 1),  /* from phandle */
            .mode  = GPIO_Mode_OUT,
            .otype = GPIO_OType_PP,
            .speed = GPIO_Speed_50MHz,
            .pupd  = GPIO_PuPd_NOPULL,
            .af    = 0,
        };
        ret = ssd0323_gpio->ops->configure_pin(ssd0323_gpio, &pin_cfg);
        if (ret < 0)
        {
            return;
        }
    }

    /* 6. 注册显示设备 (注册 chardev /dev/fb0) */
    ret = mk_disp_dev_register(&ssd0323_dev);
    if (ret < 0)
    {
        return;
    }

    /* 7. 执行 OLED 硬件初始化序列 (通过 SPI 发送命令) */
    ssd0323_init(&ssd0323_dev);

    /* 8. 绘制开机演示图案并刷新到屏幕 */
    ssd0323_draw_demo(ssd0323_dev.fb);
    ssd0323_flush(&ssd0323_dev, NULL);
}

MK_INIT_ONBOOT(ssd0323_drv_init);


#endif /* CONFIG_DRV_SSD0323 */
