/*!
    \file    system_gd32f527.c
    \brief   GD32F527 system clock init for bootloader (mkrtos boot copy)

    基于 GD32F527 固件库 CMSIS/GD/GD32F527/Source/system_gd32f527.c，
    裁剪为仅保留 __SYSTEM_CLOCK_200M_PLL_25M_HXTAL (200MHz) 路径。
    去除 main.h / systick.h 依赖和所有不必要的时钟变体。
*/
#include "mk_sys.h"

/* 25MHz 晶振, PLL → 200MHz */
uint32_t SystemCoreClock = 200000000;

/* 软件延迟 (防止 Vcore 波动) */
static void _soft_delay(uint32_t time)
{
    __IO uint32_t i;
    for (i = 0U; i < time * 10U; i++) { }
}

#define RCU_MODIFY_4(__delay) do {                                    \
    volatile uint32_t _i, _reg;                                       \
    if (0U != (__delay)) {                                            \
        for (_i = 0; _i < (__delay); _i++) { }                        \
        _reg = RCU_CFG0; _reg &= ~RCU_CFG0_AHBPSC;                    \
        _reg |= RCU_AHB_CKSYS_DIV2;   RCU_CFG0 = _reg;               \
        for (_i = 0; _i < (__delay); _i++) { }                        \
        _reg = RCU_CFG0; _reg &= ~RCU_CFG0_AHBPSC;                    \
        _reg |= RCU_AHB_CKSYS_DIV4;   RCU_CFG0 = _reg;               \
        for (_i = 0; _i < (__delay); _i++) { }                        \
        _reg = RCU_CFG0; _reg &= ~RCU_CFG0_AHBPSC;                    \
        _reg |= RCU_AHB_CKSYS_DIV8;   RCU_CFG0 = _reg;               \
        for (_i = 0; _i < (__delay); _i++) { }                        \
        _reg = RCU_CFG0; _reg &= ~RCU_CFG0_AHBPSC;                    \
        _reg |= RCU_AHB_CKSYS_DIV16;  RCU_CFG0 = _reg;               \
        for (_i = 0; _i < (__delay); _i++) { }                        \
    }                                                                 \
} while (0)

static void system_clock_200m_25m_hxtal(void)
{
    uint32_t timeout = 0U;
    uint32_t stab_flag = 0U;

    /* enable HXTAL */
    RCU_CTL |= RCU_CTL_HXTALEN;
    while (0U == (RCU_CTL & RCU_CTL_HXTALSTB) && timeout < HXTAL_STARTUP_TIMEOUT) {
        timeout++;
    }
    if (RCU_CTL & RCU_CTL_HXTALSTB) stab_flag = 1U;

    if (1U == stab_flag) {
        /* PLL = HXTAL */
        RCU_CTL &= ~RCU_CTL_PLLSTB;
        RCU_PLL = (16U | (200U << 6) | (((2U >> 1U) - 1U) << 16) |
                   (RCU_PLLSRC_HXTAL) | (8U << 24));
        RCU_CTL |= RCU_CTL_PLLEN;
        while (0U == (RCU_CTL & RCU_CTL_PLLSTB)) { }

        /* AHB = SYSCLK/1, APB1 = HCLK/4, APB2 = HCLK/2 */
        RCU_CFG0 &= ~(RCU_CFG0_AHBPSC | RCU_CFG0_APB1PSC | RCU_CFG0_APB2PSC);
        RCU_CFG0 |= (RCU_AHB_CKSYS_DIV1 | RCU_APB1_CKAHB_DIV4 | RCU_APB2_CKAHB_DIV2);

        /* 切换到 PLL */
        RCU_CFG0 &= ~RCU_CFG0_SCS;
        RCU_CFG0 |= RCU_CKSYSSRC_PLLP;
        while (RCU_SCSS_PLLP != (RCU_CFG0 & RCU_CFG0_SCSS)) { }
    }
}

void SystemInit(void)
{
    /* 使能 IRC16M, 等待稳定 */
    RCU_CTL |= RCU_CTL_IRC16MEN;
    while (0U == (RCU_CTL & RCU_CTL_IRC16MSTB)) { }

    /* 若当前时钟源是 PLL, 先做安全降频 */
    if ((RCU_CFG0 & RCU_CFG0_SCSS) == RCU_SCSS_PLLP) {
        RCU_MODIFY_4(0x50U);
    }

    RCU_CFG0 &= ~RCU_CFG0_SCS;
    _soft_delay(200U);

    /* 复位 HXTALEN / PLLEN */
    RCU_CTL &= ~(RCU_CTL_PLLEN | RCU_CTL_HXTALEN | RCU_CTL_CKMEN | RCU_CTL_HXTALBPS);
    RCU_CFG0 = 0x00000000U;

    while (RCU_SCSS_IRC16M != (RCU_CFG0 & RCU_CFG0_SCSS)) { }

    RCU_PLL = 0x24003010U;
    RCU_INT = 0x00000000U;

    /* 配置 200MHz 时钟 */
    system_clock_200m_25m_hxtal();

    /* VTOR = 0 (boot 不需要偏移) */
    nvic_vector_table_set(NVIC_VECTTAB_FLASH, 0);
}

void SystemCoreClockUpdate(void) { }
