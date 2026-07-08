#ifndef __SPI_READ_MIN_H
#define __SPI_READ_MIN_H
#include <stdint.h>
void spi_read_init(void);
int spi_flash_read(uint32_t addr, uint8_t *buf, uint32_t size);
#endif
