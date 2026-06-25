/**
 * @file recovery.c
 * @brief Bootloader 恢复模式 — 通过 UART 接收内核镜像
 *
 * 当两个 boot 槽都损坏，或 kernel_bak/kernel_golden 都无法恢复内核时进入。
 *
 * 协议: 简化 XMODEM (128 字节数据包, CRC16)
 *   1. 发送 'C' (0x43) 每秒一次，等待发送端
 *   2. 接收 SOH (0x01) + seq + ~seq + 128B data + CRC16
 *   3. ACK (0x06) 每个包，NAK (0x15) 坏包
 *   4. EOT (0x04) 结束传输
 *   5. 校验写入的内核，若有效则重启
 */

#include <stdint.h>

/* ================================================================
 * UART0 寄存器 (STM32F2xx USART1 base: 0x40011000)
 * ================================================================ */
#define USART1_BASE  0x40011000
#define USART1_SR    (*(volatile uint32_t *)(USART1_BASE + 0x00))
#define USART1_DR    (*(volatile uint32_t *)(USART1_BASE + 0x04))
#define USART1_BRR   (*(volatile uint32_t *)(USART1_BASE + 0x08))
#define USART1_CR1   (*(volatile uint32_t *)(USART1_BASE + 0x0C))

#define USART_SR_TXE  (1 << 7)
#define USART_SR_RXNE (1 << 1)
#define USART_CR1_UE  (1 << 13)
#define USART_CR1_TE  (1 << 3)
#define USART_CR1_RE  (1 << 2)

/* GPIOA (USART1 TX=PA9, RX=PA10) */
#define GPIOA_BASE   0x40020000
#define GPIOA_MODER  (*(volatile uint32_t *)(GPIOA_BASE + 0x00))
#define GPIOA_AFRH   (*(volatile uint32_t *)(GPIOA_BASE + 0x24))

#define RCC_AHB1ENR  (*(volatile uint32_t *)0x40023830)
#define RCC_APB2ENR  (*(volatile uint32_t *)0x40023844)

/* Flash 写入 */
#include "flash_write.h"

/* ================================================================
 * 地址常量
 * ================================================================ */
/* boot_sel + boot_a + boot_b + cfg_a + cfg_b */
#define CFG_AREA_SIZE       (0x1000 * 2)  /* cfg_a + cfg_b, 各 4KB */
#define KERNEL_ADDR         (CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSEL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE * 2 + CFG_AREA_SIZE)
#define KERNEL_SECTOR_SIZE  0x4000
#define KERNEL_SECTOR_COUNT 32            /* 512KB / 16KB sectors */

/* ================================================================
 * XMODEM 常量
 * ================================================================ */
#define SOH   0x01
#define EOT   0x04
#define ACK   0x06
#define NAK   0x15
#define CRC16_POLY 0x1021

/* ================================================================
 * UART 基本操作
 * ================================================================ */

static void uart_putc(char c)
{
    while (!(USART1_SR & USART_SR_TXE)) ;
    USART1_DR = (uint32_t)(uint8_t)c;
}

static int uart_getc_timeout(uint8_t *c, uint32_t timeout_ms)
{
    /* 简单轮询超时 (约 1ms 循环) */
    for (uint32_t t = 0; t < timeout_ms * 1000; t++) {
        if (USART1_SR & USART_SR_RXNE) {
            *c = (uint8_t)USART1_DR;
            return 0;
        }
        for (volatile int d = 0; d < 60; d++) ; /* 粗延时 ~1us */
    }
    return -1;
}

static void uart_init(uint32_t baud)
{
    /* 使能 GPIOA 和 USART1 时钟 */
    RCC_AHB1ENR |= (1 << 0);   /* GPIOA */
    RCC_APB2ENR |= (1 << 4);   /* USART1 */

    /* PA9 (TX): AF7, PA10 (RX): AF7 */
    GPIOA_MODER &= ~((3 << 18) | (3 << 20));
    GPIOA_MODER |= ((2 << 18) | (2 << 20));
    GPIOA_AFRH &= ~((0xF << 4) | (0xF << 8));
    GPIOA_AFRH |= ((7 << 4) | (7 << 8));

    /* 波特率 = 60MHz / (16 * USARTDIV) */
    uint32_t div = (60000000 + baud / 2) / baud;
    USART1_BRR = div;

    USART1_CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE;
}

/* ================================================================
 * CRC16 (XMODEM, 多项式 0x1021)
 * ================================================================ */

static uint16_t crc16(const uint8_t *buf, int len)
{
    uint16_t crc = 0;
    for (int i = 0; i < len; i++) {
        crc ^= (uint16_t)buf[i] << 8;
        for (int j = 0; j < 8; j++) {
            if (crc & 0x8000)
                crc = (crc << 1) ^ CRC16_POLY;
            else
                crc <<= 1;
        }
    }
    return crc;
}

/* ================================================================
 * XMODEM 接收
 * ================================================================ */

/**
 * @brief XMODEM 接收一个数据包
 * @param buf    输出缓冲区 (≥128 bytes)
 * @param seq    期望的序号 (1-based)
 * @return 0=成功, -1=NAK/超时, -2=EOT, 1=重传
 */
static int xmodem_recv_packet(uint8_t *buf, uint8_t seq)
{
    uint8_t c;
    int ret;

    /* 等待 SOH 或 EOT */
    ret = uart_getc_timeout(&c, 3000);
    if (ret < 0) return -1;  /* 超时 */

    if (c == EOT) {
        uart_putc(ACK);
        return -2;  /* 传输结束 */
    }
    if (c != SOH) {
        uart_putc(NAK);
        return 1;  /* 重试 */
    }

    /* 接收序号 */
    uint8_t rx_seq, rx_nseq;
    if (uart_getc_timeout(&rx_seq, 1000) < 0) { uart_putc(NAK); return 1; }
    if (uart_getc_timeout(&rx_nseq, 1000) < 0) { uart_putc(NAK); return 1; }

    if (rx_seq != seq || rx_nseq != (uint8_t)~seq) {
        uart_putc(NAK);
        return 1;
    }

    /* 接收 128 字节数据 */
    for (int i = 0; i < 128; i++) {
        if (uart_getc_timeout(&buf[i], 1000) < 0) {
            uart_putc(NAK);
            return 1;
        }
    }

    /* 接收 CRC16 */
    uint8_t crc_hi, crc_lo;
    if (uart_getc_timeout(&crc_hi, 1000) < 0) { uart_putc(NAK); return 1; }
    if (uart_getc_timeout(&crc_lo, 1000) < 0) { uart_putc(NAK); return 1; }

    uint16_t expected_crc = ((uint16_t)crc_hi << 8) | crc_lo;
    uint16_t computed_crc = crc16(buf, 128);

    if (computed_crc != expected_crc) {
        uart_putc(NAK);
        return 1;
    }

    uart_putc(ACK);
    return 0;
}

/* ================================================================
 * 内核写入
 * ================================================================ */

static int write_kernel_chunk(uint32_t offset, const uint8_t *data, uint32_t len)
{
    uint32_t addr = KERNEL_ADDR + offset;

    /* 扇区边界擦除 */
    if ((offset % KERNEL_SECTOR_SIZE) == 0) {
        flash_erase_sector(addr);
    }

    /* 按字写入 */
    const uint32_t *words = (const uint32_t *)data;
    uint32_t word_count = (len + 3) / 4;
    uint32_t padded[32];  /* 128/4 = 32 words */

    if (len < 128) {
        /* 最后一块，补齐 */
        for (uint32_t i = 0; i < 32; i++) {
            if (i * 4 < len)
                padded[i] = words[i];
            else
                padded[i] = 0xFFFFFFFF;  /* Flash 擦除态 */
        }
        words = padded;
        word_count = 32;
    }

    flash_program_words(addr, words, word_count);
    return 0;
}

/**
 * @brief 校验恢复后的内核
 */
static int recovery_kernel_valid(void)
{
    uint32_t sp = *(volatile uint32_t *)KERNEL_ADDR;
    uint32_t pc = *(volatile uint32_t *)(KERNEL_ADDR + 4);
    if (sp < 0x20000000 || sp > 0x20000000 + 0x100000) return 0;
    if (!(pc & 1)) return 0;
    return 1;
}

static void reboot(void)
{
    /* 软件复位: 设置 SYSRESETREQ */
    volatile uint32_t *scb_aircr = (volatile uint32_t *)0xE000ED0C;
    *scb_aircr = (0x5FA << 16) | (1 << 2);
    while (1) ;
}

/* ================================================================
 * 恢复模式入口
 * ================================================================ */

/**
 * @brief 进入恢复模式
 *
 * 由 boot_sel 或 upgrade_boot_process 在无法恢复内核时调用。
 * 通过 UART 接收内核镜像，写入 kernel 分区，校验后重启。
 */
void __attribute__((noreturn)) recovery_enter(void)
{
    uint8_t buf[128];
    uint32_t offset = 0;
    uint8_t seq = 1;
    int retry = 0;

    /* 初始化 UART (115200 8N1) */
    uart_init(115200);

    /* 等待发送端就绪: 每 1 秒发 'C' */
    uart_putc('\r');
    uart_putc('\n');
    uart_putc('R');  /* Recovery mode indicator */

    for (int i = 0; i < 30; i++) {
        uart_putc('C');
        /* 检查是否有数据到达 */
        if (USART1_SR & USART_SR_RXNE) break;
        /* delay ~1s */
        for (volatile uint32_t d = 0; d < 6000000; d++) ;
    }

    /* XMODEM 接收循环 */
    while (1) {
        int ret = xmodem_recv_packet(buf, seq);

        if (ret == 0) {
            /* 成功接收一个包 */
            write_kernel_chunk(offset, buf, 128);
            offset += 128;
            seq++;
            retry = 0;
        } else if (ret == -2) {
            /* EOT — 传输结束 */
            /* 接收第二个 EOT */
            uint8_t c;
            if (uart_getc_timeout(&c, 3000) == 0 && c == EOT) {
                uart_putc(ACK);
            }
            break;
        } else if (ret == -1) {
            /* 超时 */
            retry++;
            if (retry > 5) break;
            uart_putc('C');  /* 重新发起 */
        } else {
            /* ret == 1: 包错误，重试 */
            retry++;
            if (retry > 10) break;
        }
    }

    /* 校验恢复的内核 */
    if (recovery_kernel_valid()) {
        uart_putc('O');
        uart_putc('K');
        uart_putc('\r');
        uart_putc('\n');
        /* 延时等待 UART 发送完成 */
        for (volatile uint32_t d = 0; d < 1000000; d++) ;
        reboot();
    }

    /* 恢复失败 — 死循环 */
    uart_putc('F');
    uart_putc('L');
    while (1) { __asm__ volatile ("wfi"); }
}
