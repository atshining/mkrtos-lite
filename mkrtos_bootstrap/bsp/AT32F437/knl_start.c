
#include <mk_sys.h>
#include <boot_info.h>
#include "at32f435_437_clock.h"
#include "at_surf_f437_board_qspi_sram.h"
#include "at_surf_f437_board_sdram.h"
/**************** define print uart ******************/
#define PRINT_UART                       USART1
#define PRINT_UART_CRM_CLK               CRM_USART1_PERIPH_CLOCK
#define PRINT_UART_TX_PIN                GPIO_PINS_9
#define PRINT_UART_TX_GPIO               GPIOA
#define PRINT_UART_TX_GPIO_CRM_CLK       CRM_GPIOA_PERIPH_CLOCK
#define PRINT_UART_TX_PIN_SOURCE         GPIO_PINS_SOURCE9
#define PRINT_UART_TX_PIN_MUX_NUM        GPIO_MUX_7
#define DELAY_LOOP_PER_MS  12000UL
void delay_ms(uint32_t ms)
{
    volatile uint32_t count = ms * DELAY_LOOP_PER_MS;
    while (count > 0) {
        count--;
        // 可插入 __NOP() 防止极端优化，但多数编译器 volatile 已足够
    }
}
void uart_init(void)
{
  gpio_init_type gpio_init_struct;

// #if defined (__GNUC__) && !defined (__clang__)
//   setvbuf(stdout, NULL, _IONBF, 0);
// #endif

  /* enable the uart and gpio clock */
  crm_periph_clock_enable(PRINT_UART_CRM_CLK, TRUE);
  crm_periph_clock_enable(PRINT_UART_TX_GPIO_CRM_CLK, TRUE);

  gpio_default_para_init(&gpio_init_struct);

  /* configure the uart tx pin */
  gpio_init_struct.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
  gpio_init_struct.gpio_out_type  = GPIO_OUTPUT_PUSH_PULL;
  gpio_init_struct.gpio_mode = GPIO_MODE_MUX;
  gpio_init_struct.gpio_pins = PRINT_UART_TX_PIN;
  gpio_init_struct.gpio_pull = GPIO_PULL_NONE;
  gpio_init(PRINT_UART_TX_GPIO, &gpio_init_struct);

  gpio_pin_mux_config(PRINT_UART_TX_GPIO, PRINT_UART_TX_PIN_SOURCE, PRINT_UART_TX_PIN_MUX_NUM);

  /* configure uart param */
  usart_init(PRINT_UART, 115200, USART_DATA_8BITS, USART_STOP_1_BIT);
  usart_transmitter_enable(PRINT_UART, TRUE);
  usart_enable(PRINT_UART, TRUE);
}
void putc(int ch)
{
    usart_data_transmit(PRINT_UART, (uint16_t)ch);

    /* Loop until the end of transmission */
    while (usart_flag_get(PRINT_UART, USART_TDC_FLAG) == RESET)
        ;
}
void print_str(const char *str)
{
    for (int i = 0; str[i]; i++)
    {
        putc(str[i]);
    }
}

void USART1_IRQHandler(void)
{
    putc(0x33);
}
//! 内核镜像的开始地址
#define KERNEL_IMG_START_ADDR (CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSTRAP_TEXT_SIZE + CONFIG_DTBO_TEXT_SIZE)

static boot_info_t boot_info = {
    .flash_layer = {
        /*flash布局*/
        .flash_layer_list = {
            {
                .st_addr = CONFIG_SYS_TEXT_ADDR, /*bootstrap*/
                .size = CONFIG_BOOTSTRAP_TEXT_SIZE,
                .name = "bootstrap",
            },
            {
                .st_addr = CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSTRAP_TEXT_SIZE, /*dtbo*/
                .size = CONFIG_DTBO_TEXT_SIZE,
                .name = "dtbo",
            },
            {
                .st_addr = KERNEL_IMG_START_ADDR, /*kernel*/
                .size = CONFIG_KNL_TEXT_SIZE,
                .name = "kernel",
            },
            {
                .st_addr = CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSTRAP_TEXT_SIZE + CONFIG_KNL_TEXT_SIZE + CONFIG_DTBO_TEXT_SIZE, /*bootfs*/
                .size = CONFIG_SYS_TEXT_SIZE - (CONFIG_BOOTSTRAP_TEXT_SIZE + CONFIG_KNL_TEXT_SIZE + CONFIG_DTBO_TEXT_SIZE),
                .name = "bootfs",
            },
        },
        .flash_layer_num = 4,
    }, /*flash布局*/
    .flash = {
        .flash_list = {
            {
                .addr = CONFIG_SYS_TEXT_ADDR,
                .size = CONFIG_SYS_TEXT_SIZE,
                .is_sys_mem = 1,
                .speed = 0,
            },
        },
        .flash_num = 1,
    },
    .mem = {
        .mem_list = {
            {
                .addr = CONFIG_SYS_DATA_ADDR,
                .size = CONFIG_SYS_DATA_SIZE,
                .is_sys_mem = 1,
                .speed = 0,
            },
            {
                .addr = 0xC0000000,
                .size = 32 * 1024 * 1024,
                .is_sys_mem = 0,
                .speed = 1,
            },
            {
                .addr = QSPI_SRAM_MEM_BASE,
                .size = 8 * 1024 * 1024,
                .is_sys_mem = 0,
                .speed = 2,
            },
        },
        .mem_num = 1,
    },
};
// void delay_ms(int ms)
// {
//     for (volatile int i = 0; i < 1000000; i++)
//         ;
// }
static void mem_init(void)
{
    /* initialize qspi sram */
    qspi_sram_init();

    /* initialize sdram */
    sdram_init();
}

void jump2kernel(addr_t cpio_start, addr_t cpio_end)
{
    uint32_t jump_addr;
    SystemInit();
    system_clock_config();
    uart_init();
    // while (1)
    print_str("system startup.\n");
    // mem_init();
    //!< 检查栈顶地址是否合法,即检查此段Flash中是否已有APP程序
    if (((*(__IO uint32_t *)KERNEL_IMG_START_ADDR) & 0x2FFE0000) == CONFIG_SYS_DATA_ADDR)
    {
        __set_PRIMASK(1);

        /* disable UART */
        // USART_Reset(USART1);
        /* disable GPIO */
        // GPIO_Reset(GPIOA);
        /* disable RCC */
        // RCC_Reset();
        /* disable EXTI */
        // EXTI_Reset();

        /* disable and clean up all interrupts. */
        {
            int i;

            for (i = 0; i < 8; i++)
            {
                /* disable interrupts. */
                NVIC->ICER[i] = 0xFFFFFFFF;

                /* clean up interrupts flags. */
                NVIC->ICPR[i] = 0xFFFFFFFF;
            }
        }

        /* reset register values */
        __set_BASEPRI(0);
        __set_FAULTMASK(0);

        /* initialize main stack pointer */
        // __set_MSP(*(__IO uint32_t *)KERNEL_IMG_START_ADDR);
        __set_CONTROL(0);

        __ISB();

        __disable_irq();

        /* Set new vector table pointer */
        jump_addr = *(__IO uint32_t *)(KERNEL_IMG_START_ADDR + 4);
        _main = (void *)jump_addr;

        _main(&boot_info);
    }
}
