/**
 * @file flash_write.h
 * @brief Bootloader Flash 写入 API
 */
#pragma once
#include <stdint.h>

int flash_erase_sector(uint32_t addr);
int flash_program_words(uint32_t addr, const uint32_t *data, uint32_t words);
