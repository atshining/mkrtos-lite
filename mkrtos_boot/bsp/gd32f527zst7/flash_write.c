#include "flash_write.h"
#include "mk_sys.h"

int flash_erase_sector(uint32_t addr)
{
    fmc_unlock();
    fmc_page_erase(addr);
    fmc_lock();
    return 0;
}

int flash_program_words(uint32_t addr, const uint32_t *data, uint32_t words)
{
    uint32_t i;
    fmc_unlock();
    for (i = 0; i < words; i++) {
        fmc_word_program(addr + i * 4, data[i]);
    }
    fmc_lock();
    return 0;
}
