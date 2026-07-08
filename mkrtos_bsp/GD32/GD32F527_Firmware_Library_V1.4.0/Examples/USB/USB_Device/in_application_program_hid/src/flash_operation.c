/*!
    \file    flash_operation.c
    \brief   flash operation driver

    \version 2026-01-31, V1.4.0, firmware for GD32F527
*/

/*
    Copyright (c) 2026, GigaDevice Semiconductor Inc.

    Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

    1. Redistributions of source code must retain the above copyright notice, this
       list of conditions and the following disclaimer.
    2. Redistributions in binary form must reproduce the above copyright notice,
       this list of conditions and the following disclaimer in the documentation
       and/or other materials provided with the distribution.
    3. Neither the name of the copyright holder nor the names of its contributors
       may be used to endorse or promote products derived from this software without
       specific prior written permission.

    THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT,
INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY
OF SUCH DAMAGE.
*/

#include "flash_operation.h"

uint32_t ob_ctl_1_pre;
/*!
    \brief      erase flash
    \param[in]  address: erase start address
    \param[in]  file_length: file length
    \param[out] none
    \retval     state of FMC, refer to fmc_state_enum
*/
fmc_state_enum flash_erase(uint32_t address, uint32_t file_length)
{
    fmc_state_enum fmc_state = FMC_READY;
    uint16_t start_sector = 0U, end_sector = 0U, i = 0U;

    /* unlock the flash program erase controller */
    fmc_unlock();

    /* clear pending flags */
    fmc_flag_clear(FMC_FLAG_END | FMC_FLAG_OPERR | FMC_FLAG_WPERR | FMC_FLAG_PGMERR | FMC_FLAG_PGSERR);

    start_sector = fmc_sector_get(address);
    end_sector = fmc_sector_get(address + file_length);

    for(i = start_sector; i <= end_sector; i += 8U) {
        if(FMC_READY != fmc_sector_erase(i)) {
            while(1) {
            }
        }
    }

    /* lock the flash program erase controller */
    fmc_lock();

    return fmc_state;
}

/*!
    \brief      gets the sector of a given address
    \param[in]  address: a given address(0x08000000~0x080FFFFF)
    \param[out] none
    \retval     the sector of a given address
*/
/*!
    \brief      gets the sector of a given address
    \param[in]  addr: a given address(0x08000000~0x08780000)
    \param[out] none
    \retval     the sector of a given address
*/
uint32_t fmc_sector_get(uint32_t addr)
{
    uint32_t sector = 0U;

    if((addr < ADDR_FMC_SECTOR_1) && (addr >= ADDR_FMC_SECTOR_0)) {
        sector = CTL_SECTOR_NUMBER_0;
    } else if((addr < ADDR_FMC_SECTOR_2) && (addr >= ADDR_FMC_SECTOR_1)) {
        sector = CTL_SECTOR_NUMBER_1;
    } else if((addr < ADDR_FMC_SECTOR_3) && (addr >= ADDR_FMC_SECTOR_2)) {
        sector = CTL_SECTOR_NUMBER_2;
    } else if((addr < ADDR_FMC_SECTOR_4) && (addr >= ADDR_FMC_SECTOR_3)) {
        sector = CTL_SECTOR_NUMBER_3;
    } else if((addr < ADDR_FMC_SECTOR_5) && (addr >= ADDR_FMC_SECTOR_4)) {
        sector = CTL_SECTOR_NUMBER_4;
    } else if((addr < ADDR_FMC_SECTOR_6) && (addr >= ADDR_FMC_SECTOR_5)) {
        sector = CTL_SECTOR_NUMBER_5;
    } else if((addr < ADDR_FMC_SECTOR_7) && (addr >= ADDR_FMC_SECTOR_6)) {
        sector = CTL_SECTOR_NUMBER_6;
    } else if((addr < ADDR_FMC_SECTOR_8) && (addr >= ADDR_FMC_SECTOR_7)) {
        sector = CTL_SECTOR_NUMBER_7;
    } else if((addr < ADDR_FMC_SECTOR_9) && (addr >= ADDR_FMC_SECTOR_8)) {
        sector = CTL_SECTOR_NUMBER_8;
    } else if((addr < ADDR_FMC_SECTOR_10) && (addr >= ADDR_FMC_SECTOR_9)) {
        sector = CTL_SECTOR_NUMBER_9;
    } else if((addr < ADDR_FMC_SECTOR_11) && (addr >= ADDR_FMC_SECTOR_10)) {
        sector = CTL_SECTOR_NUMBER_10;
    } else if((addr < ADDR_FMC_SECTOR_12) && (addr >= ADDR_FMC_SECTOR_11)) {
        sector = CTL_SECTOR_NUMBER_11;
    } else if((addr < ADDR_FMC_SECTOR_13) && (addr >= ADDR_FMC_SECTOR_12)) {
        sector = CTL_SECTOR_NUMBER_12;
    } else if((addr < ADDR_FMC_SECTOR_14) && (addr >= ADDR_FMC_SECTOR_13)) {
        sector = CTL_SECTOR_NUMBER_13;
    } else if((addr < ADDR_FMC_SECTOR_15) && (addr >= ADDR_FMC_SECTOR_14)) {
        sector = CTL_SECTOR_NUMBER_14;
    } else if((addr < ADDR_FMC_SECTOR_16) && (addr >= ADDR_FMC_SECTOR_15)) {
        sector = CTL_SECTOR_NUMBER_15;
    } else if((addr < ADDR_FMC_SECTOR_17) && (addr >= ADDR_FMC_SECTOR_16)) {
        sector = CTL_SECTOR_NUMBER_16;
    } else if((addr < ADDR_FMC_SECTOR_18) && (addr >= ADDR_FMC_SECTOR_17)) {
        sector = CTL_SECTOR_NUMBER_17;
    } else if((addr < ADDR_FMC_SECTOR_19) && (addr >= ADDR_FMC_SECTOR_18)) {
        sector = CTL_SECTOR_NUMBER_18;
    } else if((addr < ADDR_FMC_SECTOR_20) && (addr >= ADDR_FMC_SECTOR_19)) {
        sector = CTL_SECTOR_NUMBER_19;
    } else if((addr < ADDR_FMC_SECTOR_21) && (addr >= ADDR_FMC_SECTOR_20)) {
        sector = CTL_SECTOR_NUMBER_20;
    } else if((addr < ADDR_FMC_SECTOR_22) && (addr >= ADDR_FMC_SECTOR_21)) {
        sector = CTL_SECTOR_NUMBER_21;
    } else if((addr < ADDR_FMC_SECTOR_23) && (addr >= ADDR_FMC_SECTOR_22)) {
        sector = CTL_SECTOR_NUMBER_22;
    } else if((addr < ADDR_FMC_SECTOR_24) && (addr >= ADDR_FMC_SECTOR_23)) {
        sector = CTL_SECTOR_NUMBER_23;
    } else if((addr < ADDR_FMC_SECTOR_25) && (addr >= ADDR_FMC_SECTOR_24)) {
        sector = CTL_SECTOR_NUMBER_24;
    } else if((addr < ADDR_FMC_SECTOR_26) && (addr >= ADDR_FMC_SECTOR_25)) {
        sector = CTL_SECTOR_NUMBER_25;
    } else if((addr < ADDR_FMC_SECTOR_27) && (addr >= ADDR_FMC_SECTOR_26)) {
        sector = CTL_SECTOR_NUMBER_26;
    } else if((addr < ADDR_FMC_SECTOR_28) && (addr >= ADDR_FMC_SECTOR_27)) {
        sector = CTL_SECTOR_NUMBER_27;
    } else if((addr < ADDR_FMC_SECTOR_29) && (addr >= ADDR_FMC_SECTOR_28)) {
        sector = CTL_SECTOR_NUMBER_28;
    } else if((addr < ADDR_FMC_SECTOR_30) && (addr >= ADDR_FMC_SECTOR_29)) {
        sector = CTL_SECTOR_NUMBER_29;
    } else if((addr < ADDR_FMC_SECTOR_31) && (addr >= ADDR_FMC_SECTOR_30)) {
        sector = CTL_SECTOR_NUMBER_30;
    } else if((addr < ADDR_FMC_SECTOR_32) && (addr >= ADDR_FMC_SECTOR_31)) {
        sector = CTL_SECTOR_NUMBER_31;
    } else if((addr < ADDR_FMC_SECTOR_33) && (addr >= ADDR_FMC_SECTOR_32)) {
        sector = CTL_SECTOR_NUMBER_32;
    } else if((addr < ADDR_FMC_SECTOR_34) && (addr >= ADDR_FMC_SECTOR_33)) {
        sector = CTL_SECTOR_NUMBER_33;
    } else if((addr < ADDR_FMC_SECTOR_35) && (addr >= ADDR_FMC_SECTOR_34)) {
        sector = CTL_SECTOR_NUMBER_34;
    } else if((addr < ADDR_FMC_SECTOR_36) && (addr >= ADDR_FMC_SECTOR_35)) {
        sector = CTL_SECTOR_NUMBER_35;
    } else if((addr < ADDR_FMC_SECTOR_37) && (addr >= ADDR_FMC_SECTOR_36)) {
        sector = CTL_SECTOR_NUMBER_36;
    } else if((addr < ADDR_FMC_SECTOR_38) && (addr >= ADDR_FMC_SECTOR_37)) {
        sector = CTL_SECTOR_NUMBER_37;
    } else if((addr < ADDR_FMC_SECTOR_39) && (addr >= ADDR_FMC_SECTOR_38)) {
        sector = CTL_SECTOR_NUMBER_38;
    } else if((addr < ADDR_FMC_SECTOR_40) && (addr >= ADDR_FMC_SECTOR_39)) {
        sector = CTL_SECTOR_NUMBER_39;
    } else if((addr < ADDR_FMC_SECTOR_41) && (addr >= ADDR_FMC_SECTOR_40)) {
        sector = CTL_SECTOR_NUMBER_40;
    } else if((addr < ADDR_FMC_SECTOR_42) && (addr >= ADDR_FMC_SECTOR_41)) {
        sector = CTL_SECTOR_NUMBER_41;
    } else if((addr < ADDR_FMC_SECTOR_43) && (addr >= ADDR_FMC_SECTOR_42)) {
        sector = CTL_SECTOR_NUMBER_42;
    } else if((addr < ADDR_FMC_SECTOR_44) && (addr >= ADDR_FMC_SECTOR_43)) {
        sector = CTL_SECTOR_NUMBER_43;
    } else if((addr < ADDR_FMC_SECTOR_45) && (addr >= ADDR_FMC_SECTOR_44)) {
        sector = CTL_SECTOR_NUMBER_44;
    } else if((addr < ADDR_FMC_SECTOR_46) && (addr >= ADDR_FMC_SECTOR_45)) {
        sector = CTL_SECTOR_NUMBER_45;
    } else if((addr < ADDR_FMC_SECTOR_47) && (addr >= ADDR_FMC_SECTOR_46)) {
        sector = CTL_SECTOR_NUMBER_46;
    } else if((addr < ADDR_FMC_SECTOR_48) && (addr >= ADDR_FMC_SECTOR_47)) {
        sector = CTL_SECTOR_NUMBER_47;
    } else if((addr < ADDR_FMC_SECTOR_49) && (addr >= ADDR_FMC_SECTOR_48)) {
        sector = CTL_SECTOR_NUMBER_48;
    } else if((addr < ADDR_FMC_SECTOR_50) && (addr >= ADDR_FMC_SECTOR_49)) {
        sector = CTL_SECTOR_NUMBER_49;
    } else if((addr < ADDR_FMC_SECTOR_51) && (addr >= ADDR_FMC_SECTOR_50)) {
        sector = CTL_SECTOR_NUMBER_50;
    } else if((addr < ADDR_FMC_SECTOR_52) && (addr >= ADDR_FMC_SECTOR_51)) {
        sector = CTL_SECTOR_NUMBER_51;
    } else if((addr < ADDR_FMC_SECTOR_53) && (addr >= ADDR_FMC_SECTOR_52)) {
        sector = CTL_SECTOR_NUMBER_52;
    } else {
        sector = CTL_SECTOR_NUMBER_53;
    }

    return sector;
}

/*!
    \brief      write data to sectors of memory
    \param[in]  data: data to be written
    \param[in]  addr: sector address/code
    \param[in]  len: length of data to be written (in bytes)
    \param[out] none
    \retval     MAL_OK if all operations are OK, MAL_FAIL else
*/
fmc_state_enum iap_data_write(uint8_t *data, uint32_t addr, uint32_t len)
{
    uint32_t idx = 0U;
    fmc_state_enum fmc_state = FMC_READY;

    /* check if the address is in protected area */
    if(IS_PROTECTED_AREA(addr)) {
        return FMC_BUSY;
    }

    /* unlock the flash program erase controller */
    fmc_unlock();

    /* clear pending flags */
    fmc_flag_clear(FMC_FLAG_END | FMC_FLAG_OPERR | FMC_FLAG_WPERR | FMC_FLAG_PGMERR | FMC_FLAG_PGSERR);

    /* data received are word multiple */
    for(idx = 0U; idx < len; idx += 2U) {
        if(FMC_READY == (fmc_state = fmc_halfword_program(addr, *(uint32_t *)(data + idx)))) {
            addr += 2U;
        } else {
            while(1) {
            }
        }
    }

    /* lock the flash program erase controller */
    fmc_lock();

    return fmc_state;
}

/*!
    \brief      program option byte
    \param[in]  mem_add: target address
    \param[in]  data: pointer to target data
    \param[out] none
    \retval     state of FMC, refer to fmc_state_enum
*/
fmc_state_enum option_byte_write(uint32_t mem_add, uint8_t *data, uint16_t len)
{
    fmc_state_enum fmc_state ;

    /* unlock the flash program erase controller */
    fmc_unlock();

    /* clear pending flags */
    fmc_flag_clear(FMC_FLAG_END | FMC_FLAG_OPERR | FMC_FLAG_WPERR | FMC_FLAG_PGMERR | FMC_FLAG_PGSERR);

    fmc_state = fmc_ready_wait(FMC_TIMEOUT_COUNT);

    if(FMC_READY == fmc_state) {
        /* authorize the small information block programming */
        ob_unlock();

        /* start erase the option byte */
        user_ob_erase(mem_add);

        uint32_t nRST_STDBY = 0U;
        uint32_t nRST_DPSLP = 0U;
        uint32_t nWDG_HW = 0U;
        uint32_t BB = 0U;
        uint32_t BOR_TH = 0U;
        uint16_t WP0_0_11 = 0U;
        uint16_t WP0_12_19 = 0U;
        uint32_t WP1 = 0U;
        uint32_t reg0 = FMC_OBCTL0;
        uint32_t reg1 = FMC_OBCTL1;
        uint32_t reg = 0U;

        ob_start();

        if(OPT_BYTE_ADDR1 == mem_add) {
            if(1U == ((data[0] >> 7U) & 0x01U)) {
                nRST_STDBY = OB_STDBY_NRST;
            } else {
                nRST_STDBY = OB_STDBY_RST;
            }

            if(1U == ((data[0] >> 6U) & 0x01U)) {
                nRST_DPSLP = OB_DEEPSLEEP_NRST;
            } else {
                nRST_DPSLP = OB_DEEPSLEEP_RST;
            }

            if(1U == ((data[0] >> 5U) & 0x01U)) {
                nWDG_HW = OB_FWDGT_SW;
            } else {
                nWDG_HW = OB_FWDGT_HW;
            }

            ob_user_write(nWDG_HW, nRST_DPSLP, nRST_STDBY);

            ob_security_protection_config(data[1]);

            reg0 = FMC_OBCTL0;

            if(0U == ((data[0] >> 2U) & 0x03U)) {
                BOR_TH = OB_BOR_TH_VALUE3;
            } else if(1U == ((data[0] >> 2U) & 0x03U)) {
                BOR_TH = OB_BOR_TH_VALUE2;
            } else if(2U == ((data[0] >> 2U) & 0x03U)) {
                BOR_TH = OB_BOR_TH_VALUE1;
            } else {
                BOR_TH = OB_BOR_TH_OFF;
            }
            ob_user_bor_threshold(BOR_TH);

            if(1U == ((data[0] >> 4U) & 0x01U)) {
                BB = OB_BB_ENABLE;
            } else {
                BB = OB_BB_DISABLE;
            }
            ob_boot_mode_config(BB);

            WP0_0_11 = (data[8] | (data[9] << 8U)) & 0x0FFFU;

            if(RESET != (FMC_OBCTL0 & FMC_OBCTL0_DRP)) {
                while(1) {
                }
            }
            /* wait for the FMC ready */
            fmc_state = fmc_ready_wait(FMC_TIMEOUT_COUNT);

            reg0 &= (~((uint32_t)0x0FFFU << 16U));

            if(FMC_READY == fmc_state) {
                reg = (WP0_0_11 << 16U);
                FMC_OBCTL0 = reg0 | reg;
            }

            WP0_12_19 = data[12] & 0xFFU;

            if(RESET != (FMC_OBCTL0 & FMC_OBCTL0_DRP)) {
                while(1) {
                }
            }
            /* wait for the FMC ready */
            fmc_state = fmc_ready_wait(FMC_TIMEOUT_COUNT);

            reg0 = 0x0FFFFF00;

            if(FMC_READY == fmc_state) {
                reg = WP0_12_19 | 0x0FFFFF00;
                FMC_OBCTL1 = reg & ob_ctl_1_pre;
            }

        } else if(OPT_BYTE_ADDR2 == mem_add){
            reg1 = FMC_OBCTL1;

            WP1 = ((data[12]<< 8U) | ((data[8] | (data[9] << 8U))<< 16U)) & 0x0FFFFF00U;

            if(RESET != (FMC_OBCTL0 & FMC_OBCTL0_DRP)) {
                while(1) {
                }
            }
            /* wait for the FMC ready */
            fmc_state = fmc_ready_wait(FMC_TIMEOUT_COUNT);

            reg1 &= (~((uint32_t)0x0FFFFFU << 8U));

            if(FMC_READY == fmc_state) {
                reg = WP1;
                ob_ctl_1_pre = reg1 | reg ;
            }
        }

        ob_start();
    }

    if(EFUSE_BYTE_ADDR == mem_add) {
        /* write EFUSE_CTL register */
        efuse_ctrl_unlock();
        efuse_control_write(data[0]);
        efuse_ctrl_lock();
        /* write EFUSE_DATA register */
        efuse_user_data_unlock();
        efuse_user_data_write(data[4]);
        efuse_user_data_lock();
    }
    /* lock the flash program erase controller */
    fmc_lock();

    return fmc_state;
}

/*!
    \brief      user erase option byte
    \param[in]  opt_addr: option byte address
    \param[out] none
    \retval     none
*/
void user_ob_erase(uint32_t opt_addr)
{
    uint32_t reg, reg1;
    fmc_state_enum fmc_state = FMC_READY;
    /* wait for the FMC ready */
    fmc_state = fmc_ready_wait(FMC_TIMEOUT_COUNT);
    reg = FMC_OBCTL0;
    reg1 = 0x0FFFFFFF;

    if(FMC_READY == fmc_state) {
        if(OPT_BYTE_ADDR1 == opt_addr) {
            /* reset the OB_FWDGT, OB_DEEPSLEEP and OB_STDBY, set according to ob_fwdgt ,ob_deepsleep and ob_stdby */
            reg |= (FMC_OBCTL0_NWDG_HW | FMC_OBCTL0_NRST_DPSLP | FMC_OBCTL0_NRST_STDBY);
            /* reset the BOR level */
            reg |= FMC_OBCTL0_BOR_TH;
            /* reset option byte boot bank value */
            reg &= ~FMC_OBCTL0_BB;

            /* reset drp and wp value */
            reg |= FMC_OBCTL0_WP0;
            reg &= (~FMC_OBCTL0_DRP);
            FMC_OBCTL0 = reg;
        } else {
            reg1 |= FMC_OBCTL1;
            FMC_OBCTL1 = reg1;
        }
    }
}

/*!
    \brief      jump to execute address
    \param[in]  addr: execute address
    \param[out] none
    \retval     none
*/
void jump_to_execute(uint32_t addr)
{
    static uint32_t stack_addr = 0U, exe_addr = 0U;

    /* set interrupt vector base address */
    SCB->VTOR = addr;
    __DSB();

    /* init user application's stack pointer and execute address */
    stack_addr = *(uint32_t *)addr;
    exe_addr = *(uint32_t *)(addr + 4U);

    /* re-configure MSP */
    __set_MSP(stack_addr);

    (*((void (*)())exe_addr))();
}

/*!
    \brief      reset all register
    \param[in]  none
    \param[out] none
    \retval     none
*/
void register_reset(void)
{
    /* disable systick */
    SysTick->CTRL = 0U;
    SysTick->VAL = 0U;

    /* reset Peripherals */
    RCU_APB2RST = 0xFFFFFFFFU;
    RCU_APB2RST = 0x00000000U;
    RCU_APB1RST = 0xFFFFFFFFU;
    RCU_APB1RST = 0x00000000U;
    RCU_AHB1RST = 0xFFFFFFFFU;
    RCU_AHB1RST = 0x00000000U;
    RCU_AHB2RST = 0xFFFFFFFFU;
    RCU_AHB2RST = 0x00000000U;
    RCU_AHB3RST = 0xFFFFFFFFU;
    RCU_AHB3RST = 0x00000000U;
    RCU_APB2EN = 0x00000000U;
    RCU_APB1EN = 0x00000000U;
    RCU_AHB1EN = 0x00100000U;
    RCU_AHB2EN = 0x00000000U;

    rcu_deinit();

    RCU_CFG0 = 0x00000000U;
    RCU_CFG1 = 0x00000000U;
}
