/**
 * @file spi_read_min.h
 * @brief Bootloader 最小 SPI Flash 读取 API
 */
#pragma once
#include <stdint.h>

void spi_read_init(void);
void spi_flash_read(uint32_t addr, uint8_t *buf, uint32_t len);
