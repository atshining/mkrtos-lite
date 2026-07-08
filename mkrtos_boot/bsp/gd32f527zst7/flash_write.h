#ifndef __FLASH_WRITE_H
#define __FLASH_WRITE_H
#include <types.h>
int flash_erase_sector(uint32_t addr);
int flash_program_words(uint32_t addr, const uint32_t *data, uint32_t words);
#endif
