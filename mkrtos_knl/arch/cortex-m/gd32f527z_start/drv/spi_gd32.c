/*
 * spi_gd32.c — GD32F5xx SPI 总线驱动 (mk_spi_bus_ops 实现)
 *
 * 支持 mk_spi_bus_t 框架接口，供共享设备驱动 (w25qxx 等) 使用。
 * 每个 SPI 外设注册为一个总线，暴露为 /dev/spiN chardev。
 *
 * Compatible: gd,gd32-spi
 */

#define MK_HT_COMPAT  gd_gd32_spi
#include "htree/mk_hardtree_driver.h"

#include <gd32f527.h>
#include <types.h>
#include <spi_core.h>
#include <spinlock.h>
#include <gpio_core.h>
#include <auto_call.h>
#include <err.h>

#if IS_ENABLED(CONFIG_DRV_SPI_GD32)

/* ---- RCU 时钟查表 ---- */
static uint32_t spi_get_rcu(uint32_t periph)
{
    if (periph == SPI0) return RCU_SPI0;
    if (periph == SPI1) return RCU_SPI1;
    if (periph == SPI2) return RCU_SPI2;
    return 0;
}

/* ---- 每实例静态数据 ---- */
#define MK_SPI_INST_DECLARE(_id) \
    static mk_spi_bus_t MK_CAT(spi_bus_, _id) = { \
        .bus_id  = _id, \
        .hw_base = (void *)(uintptr_t)MK_HT_DRIVER_PROP_ELEM(_id, reg, 0, 0), \
    }
MK_HT_DRIVER_FOREACH(MK_SPI_INST_DECLARE);

/* ================================================================
 * 通用枚举 → GD32 BSP 映射 (configure 回调)
 * ================================================================ */

static void gd32_spi_apply_config(uint32_t periph, const mk_spi_config_t *cfg)
{
    spi_parameter_struct s;

    spi_disable(periph);

    spi_struct_para_init(&s);
    s.device_mode = (cfg->mode == MK_SPI_MODE_MASTER) ? SPI_MASTER : SPI_SLAVE;
    s.trans_mode  = (cfg->direction <= MK_SPI_DIR_1LINE_TX)
                    ? (cfg->direction == MK_SPI_DIR_2LINES ? SPI_TRANSMODE_FULLDUPLEX
                       : cfg->direction == MK_SPI_DIR_2LINES_RXONLY ? SPI_TRANSMODE_RECEIVEONLY
                       : cfg->direction == MK_SPI_DIR_1LINE_RX ? SPI_TRANSMODE_RECEIVEONLY
                       : SPI_TRANSMODE_BDTRANSMIT)
                    : SPI_TRANSMODE_FULLDUPLEX;
    s.frame_size  = (cfg->data_size == MK_SPI_DATASIZE_16)
                    ? SPI_FRAMESIZE_16BIT : SPI_FRAMESIZE_8BIT;
    s.nss         = (cfg->nss == MK_SPI_NSS_HARD) ? MK_SPI_NSS_HARD : MK_SPI_NSS_SOFT;
    s.endian      = (cfg->first_bit == MK_SPI_FIRSTBIT_LSB)
                    ? SPI_ENDIAN_LSB : SPI_ENDIAN_MSB;

    /* CPOL + CPHA → clock_polarity_phase */
    if (cfg->cpol == MK_SPI_CPOL_LOW && cfg->cpha == MK_SPI_CPHA_1EDGE)
        s.clock_polarity_phase = SPI_CK_PL_LOW_PH_1EDGE;
    else if (cfg->cpol == MK_SPI_CPOL_LOW && cfg->cpha == MK_SPI_CPHA_2EDGE)
        s.clock_polarity_phase = SPI_CK_PL_LOW_PH_2EDGE;
    else if (cfg->cpol == MK_SPI_CPOL_HIGH && cfg->cpha == MK_SPI_CPHA_1EDGE)
        s.clock_polarity_phase = SPI_CK_PL_HIGH_PH_1EDGE;
    else
        s.clock_polarity_phase = SPI_CK_PL_HIGH_PH_2EDGE;

    /* prescaler: 通用 0-7 → GD32 SPI_PSC_* (同值) */
    s.prescale = (cfg->prescaler <= MK_SPI_PRESCALER_256)
                 ? (uint8_t)cfg->prescaler : SPI_PSC_2;

    spi_init(periph, &s);
    spi_enable(periph);
}

/* ================================================================
 * mk_spi_bus_ops 实现
 * ================================================================ */

static int gd32_spi_init(mk_spi_bus_t *bus)
{
    uint32_t rcu = spi_get_rcu((uint32_t)(uintptr_t)bus->hw_base);
    if (!rcu) return -ENODEV;
    rcu_periph_clock_enable(rcu);
    gd32_spi_apply_config((uint32_t)(uintptr_t)bus->hw_base, &bus->config);
    return 0;
}

static void gd32_spi_deinit(mk_spi_bus_t *bus)
{
    uint32_t rcu = spi_get_rcu((uint32_t)(uintptr_t)bus->hw_base);
    spi_disable((uint32_t)(uintptr_t)bus->hw_base);
    if (rcu) rcu_periph_clock_disable(rcu);
}

static int gd32_spi_configure(mk_spi_bus_t *bus, const mk_spi_config_t *cfg)
{
    if (!cfg) return -EINVAL;
    gd32_spi_apply_config((uint32_t)(uintptr_t)bus->hw_base, cfg);
    bus->config = *cfg;
    return 0;
}

static int gd32_spi_transfer_poll(mk_spi_bus_t *bus, const uint8_t *tx,
                                   uint8_t *rx, size_t len)
{
    uint32_t periph = (uint32_t)(uintptr_t)bus->hw_base;

    for (size_t i = 0; i < len; i++)
    {
        uint8_t tx_byte = tx ? tx[i] : 0xFFU;

        /* 等待 TX 缓冲区空 */
        while (RESET == spi_i2s_flag_get(periph, SPI_FLAG_TBE)) { }
        spi_i2s_data_transmit(periph, tx_byte);

        /* 等待 RX 缓冲区非空 */
        while (RESET == spi_i2s_flag_get(periph, SPI_FLAG_RBNE)) { }
        uint8_t rx_byte = (uint8_t)spi_i2s_data_receive(periph);
        if (rx) rx[i] = rx_byte;
    }
    return (int)len;
}

/**
 * @brief CS 片选控制 — GD32 NSSDRV 位 (SPI_CTL0 bit 3)
 */
static void gd32_spi_cs_control(mk_spi_bus_t *bus, int assert)
{
    uint32_t periph = (uint32_t)(uintptr_t)bus->hw_base;

    if (assert)
    {
        /* NSSDRV=1 → NSS 拉低选中 */
        SPI_CTL1(periph) |= (uint32_t)SPI_CTL1_NSSDRV;
    }
    else
    {
        /* 等待传输完成，然后 NSSDRV=0 → NSS 拉高释放 */
        while (RESET == spi_i2s_flag_get(periph, SPI_FLAG_TRANS)) { }
        SPI_CTL1(periph) &= ~(uint32_t)SPI_CTL1_NSSDRV;
    }
}

static const mk_spi_bus_ops_t gd32_spi_ops = {
    .init          = gd32_spi_init,
    .deinit        = gd32_spi_deinit,
    .configure     = gd32_spi_configure,
    .transfer_poll = gd32_spi_transfer_poll,
    .transfer_start = NULL,
    .set_mode       = NULL,
    .cs_control     = gd32_spi_cs_control,
};

/* ================================================================
 * 驱动初始化 — 注册所有 enabled 的 SPI 总线
 * ================================================================ */

static void spi_gd32_init(void)
{
#define MK_SPI_REG_ONE(_id) do { \
    mk_spi_bus_t *bus = &MK_CAT(spi_bus_, _id); \
    bus->name = "spi" MK_STR(_id); \
    bus->ops  = &gd32_spi_ops; \
    bus->config = (mk_spi_config_t){ \
        .mode = MK_SPI_MODE_MASTER, .direction = MK_SPI_DIR_2LINES, \
        .data_size = MK_SPI_DATASIZE_8, .cpol = MK_SPI_CPOL_LOW, \
        .cpha = MK_SPI_CPHA_1EDGE, .first_bit = MK_SPI_FIRSTBIT_MSB, \
        .prescaler = MK_SPI_PRESCALER_8, .nss = MK_SPI_NSS_SOFT, .crc_poly = 0, \
    }; \
    mk_spi_bus_register(bus); \
} while(0)
    MK_HT_DRIVER_FOREACH(MK_SPI_REG_ONE);
}
MK_INIT_HIGH_HAD(spi_gd32_init);

#endif /* CONFIG_DRV_SPI_GD32 */
