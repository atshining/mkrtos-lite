/**
 * @file spi_read_min.c
 * @brief Bootloader 最小 SPI Flash 读取 (W25Qxx Read Data 0x03)
 *
 * 仅支持 SPI2 (PB13=SCK, PB14=MISO, PB15=MOSI, PB12=CS)
 * 轮询模式，用于读取 kernel_bak / kernel_golden 分区。
 */

#include <stdint.h>
#include "spi_read_min.h"

/* SPI2 寄存器基址 */
#define SPI2_BASE    0x40003800
#define SPI2_CR1     (*(volatile uint32_t *)(SPI2_BASE + 0x00))
#define SPI2_SR      (*(volatile uint32_t *)(SPI2_BASE + 0x08))
#define SPI2_DR      (*(volatile uint32_t *)(SPI2_BASE + 0x0C))

/* SPI_CR1 位 */
#define SPI_CR1_SPE  (1 << 6)
#define SPI_CR1_BR_DIV16 (3 << 3)
#define SPI_CR1_MSTR (1 << 2)
#define SPI_CR1_SSI  (1 << 8)
#define SPI_CR1_SSM  (1 << 9)
#define SPI_CR1_CPOL (1 << 1)
#define SPI_CR1_CPHA (1 << 0)

/* SPI_SR 位 */
#define SPI_SR_TXE   (1 << 1)
#define SPI_SR_RXNE  (1 << 0)
#define SPI_SR_BSY   (1 << 7)

/* GPIOB 寄存器基址 (用于手动 CS 控制) */
#define GPIOB_BASE   0x40020400
#define GPIOB_MODER  (*(volatile uint32_t *)(GPIOB_BASE + 0x00))
#define GPIOB_ODR    (*(volatile uint32_t *)(GPIOB_BASE + 0x14))
#define RCC_AHB1ENR  (*(volatile uint32_t *)0x40023830)

#define CS_PIN  12  /* PB12 */

static uint8_t spi_transfer(uint8_t tx)
{
    while (!(SPI2_SR & SPI_SR_TXE))
        ;
    *(volatile uint8_t *)&SPI2_DR = tx;
    while (!(SPI2_SR & SPI_SR_RXNE))
        ;
    while (SPI2_SR & SPI_SR_BSY)
        ;
    return (uint8_t)SPI2_DR;
}

static void cs_low(void)
{
    GPIOB_ODR &= ~(1 << CS_PIN);
}

static void cs_high(void)
{
    GPIOB_ODR |= (1 << CS_PIN);
}

/**
 * @brief 初始化 SPI2 用于 SPI Flash 读取
 *
 * 最简配置: Master mode, CPOL=0, CPHA=0, 8-bit, ~3.75MHz (60MHz/16)
 * PB12 作为手动 CS
 */
void spi_read_init(void)
{
    /* 使能 GPIOB 和 SPI2 时钟 */
    RCC_AHB1ENR |= (1 << 1);   /* GPIOB */
    {
        volatile uint32_t *rcc_apb1 = (volatile uint32_t *)0x40023840;
        *rcc_apb1 |= (1 << 14);  /* SPI2 */
    }

    /* 配置 PB12 为输出 (手动 CS) */
    GPIOB_MODER &= ~(3 << (CS_PIN * 2));
    GPIOB_MODER |= (1 << (CS_PIN * 2));
    cs_high();

    /* SPI2 配置: Master, SSM, 波特率 fPCLK/16 */
    SPI2_CR1 = SPI_CR1_SSM | SPI_CR1_SSI | SPI_CR1_MSTR
             | SPI_CR1_BR_DIV16 | SPI_CR1_SPE;
}

/**
 * @brief 从 SPI Flash 读取数据 (Read Data 03h)
 *
 * @param addr  24-bit Flash 地址
 * @param buf   输出缓冲区
 * @param len   读取长度
 */
void spi_flash_read(uint32_t addr, uint8_t *buf, uint32_t len)
{
    cs_low();

    /* 发送 Read Data 命令 (0x03) + 24-bit 地址 */
    spi_transfer(0x03);
    spi_transfer((uint8_t)(addr >> 16));
    spi_transfer((uint8_t)(addr >> 8));
    spi_transfer((uint8_t)(addr));

    /* 读取数据 */
    for (uint32_t i = 0; i < len; i++) {
        buf[i] = spi_transfer(0xFF);
    }

    cs_high();
}
