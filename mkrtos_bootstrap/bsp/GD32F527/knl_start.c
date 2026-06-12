
#include <mk_sys.h>
#include <gd32f527.h>
#include <boot_info.h>
void uart_init(void)
{
    rcu_periph_clock_enable( RCU_GPIOB);

    /* enable USART clock */
    rcu_periph_clock_enable(RCU_USART0);

    /* connect port to USARTx_Tx */
    gpio_af_set(GPIOB, GPIO_AF_7, GPIO_PIN_6);

    /* connect port to USARTx_Rx */
    gpio_af_set(GPIOB, GPIO_AF_7, GPIO_PIN_7);

    /* configure USART Tx as alternate function push-pull */
    gpio_mode_set(GPIOB, GPIO_MODE_AF, GPIO_PUPD_PULLUP,GPIO_PIN_6);
    gpio_output_options_set(GPIOB, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ,GPIO_PIN_6);

    /* configure USART Rx as alternate function push-pull */
    gpio_mode_set(GPIOB, GPIO_MODE_AF, GPIO_PUPD_PULLUP,GPIO_PIN_7);
    gpio_output_options_set(GPIOB, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ,GPIO_PIN_7);

    /* USART configure */
    usart_deinit(USART0);
    usart_baudrate_set(USART0,115200U);
    usart_receive_config(USART0, USART_RECEIVE_ENABLE);
    usart_transmit_config(USART0, USART_TRANSMIT_ENABLE);
    usart_enable(USART0);
}
void putc(int ch)
{
    usart_data_transmit(USART0, (uint8_t)ch);

    while (RESET == usart_flag_get(USART0, USART_FLAG_TBE))
        ;
}
void print_str(const char *str)
{
    for (int i = 0; str[i]; i++)
    {
        putc(str[i]);
    }
}
#define EX_SDRAM_ADDR 0x80000000
#define EX_SDRAM_SIZE (8 * 1024 * 1024)
static void sdram_init(void)
{
    
}

int sram_test(void)
{
    
    return 1;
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
                .addr = 0x10000000, /*ccm*/
                .size = 0x10000,    /*64KB*/
                .speed = 0,
            },
        },
        .mem_num = 1,
    },
};
volatile static uint32_t delay;
void SysTick_Handler(void)
{
    if(0U != delay) {
        delay--;
    }
}

void delay_1ms(uint32_t count)
{
    delay = count;

    while(0U != delay) {
    }
}

__IO uint32_t sram_handler_flag = 1U;
__IO uint32_t flash_handler_flag = 1U;
/*!
    \brief      this function handles MemManage exception
    \param[in]  none
    \param[out] none
    \retval     none
*/
void MemManage_Handler(void)
{
    if(1U == sram_handler_flag) {
        sram_handler_flag = 0U;
        print_str("write SRAM causes memory management fault occurred\r\n");
    } else if(1U == flash_handler_flag) {
        flash_handler_flag = 0U;
        print_str("read FLASH causes memory management fault occurred\r\n");
    } else {
    }

    /* if Memory Manage exception occurs, go to infinite loop */
    while(1) {
    }
}

/*!
    \brief      enable the MPU
    \param[in]  MPU_Control: select a different MPU mode
      \arg        MPU_MODE_HFNMI_PRIVDEF_NONE: HFNMIENA and PRIVDEFENA are 0
      \arg        MPU_MODE_HARDFAULT_NMI: use the MPU for memory accesses by HardFault and NMI handlers only
      \arg        MPU_MODE_PRIV_DEFAULT: enables the default memory map as a background region for privileged access only
      \arg        MPU_MODE_HFNMI_PRIVDEF: HFNMIENA and PRIVDEFENA are 1
    \param[out] none
    \retval     none
*/
__STATIC_INLINE void mpu_enable(uint32_t MPU_Control)
{
    __DMB();
    /* enable the MPU */
    MPU->CTRL = MPU_Control | MPU_CTRL_ENABLE_Msk;
#ifdef SCB_SHCSR_MEMFAULTENA_Msk
    SCB->SHCSR |= SCB_SHCSR_MEMFAULTENA_Msk;
#endif
    __DSB();
    __ISB();
}

/*!
    \brief      disable the MPU
    \param[in]  none
    \param[out] none
    \retval     none
*/
__STATIC_INLINE void mpu_disable(void)
{
    __DMB();
#ifdef SCB_SHCSR_MEMFAULTENA_Msk
    SCB->SHCSR &= ~SCB_SHCSR_MEMFAULTENA_Msk;
#endif
    /* disable the MPU */
    MPU->CTRL  &= ~MPU_CTRL_ENABLE_Msk;
    __DSB();
    __ISB();
}

/*!
    \brief      configure the MPU attributes
    \param[in]  none
    \param[out] none
    \retval     none
*/
static void mpu_config(void)
{
    mpu_region_init_struct region_init_struct;
    mpu_attribute_init_struct attribute_init_struct;

    mpu_region_struct_para_init(&region_init_struct);
    mpu_attribute_struct_para_init(&attribute_init_struct);

    /* disable the MPU */
    mpu_disable();

    /* configure the MPU attributes for SRAM */
    region_init_struct.region_number         = MPU_REGION_NUMBER0;
    region_init_struct.region_base_address   = 0x20002000U;
    region_init_struct.region_limit_address  = 0x20002000U;
    region_init_struct.access_permission     = MPU_REGION_PRIVILEGED_RO;
    region_init_struct.shareability          = MPU_ACCESS_NOT_SHAREABLE;
    region_init_struct.instruction_exec      = MPU_INSTRUCTION_EXEC_PERMIT;
    region_init_struct.attribute_index       = MPU_ATTRIBUTE_NUMBER4;
    mpu_region_config(&region_init_struct);

    attribute_init_struct.attribute_number   = MPU_ATTRIBUTE_NUMBER4;
    attribute_init_struct.memory_type        = MPU_MEMORY_NORMAL;
    attribute_init_struct.outer_attributes   = MPU_NORMAL_OUTER_WT_TRAN_RW_ALLOC;
    attribute_init_struct.inner_attributes   = MPU_NORMAL_INNER_WT_TRAN_RW_ALLOC;
    mpu_attribute_config(&attribute_init_struct);
    mpu_region_enable();
    
    /* configure the MPU attributes for SRAM */
    region_init_struct.region_number         = MPU_REGION_NUMBER1;
    region_init_struct.region_base_address   = 0x20000000U;
    region_init_struct.region_limit_address  = 0x20001000U;
    region_init_struct.access_permission     = MPU_REGION_ALL_RW;
    region_init_struct.shareability          = MPU_ACCESS_NOT_SHAREABLE;
    region_init_struct.instruction_exec      = MPU_INSTRUCTION_EXEC_PERMIT;
    region_init_struct.attribute_index       = MPU_ATTRIBUTE_NUMBER4;
    mpu_region_config(&region_init_struct);

    attribute_init_struct.attribute_number   = MPU_ATTRIBUTE_NUMBER4;
    attribute_init_struct.memory_type        = MPU_MEMORY_NORMAL;
    attribute_init_struct.outer_attributes   = MPU_NORMAL_OUTER_WT_TRAN_RW_ALLOC;
    attribute_init_struct.inner_attributes   = MPU_NORMAL_INNER_WT_TRAN_RW_ALLOC;
    mpu_attribute_config(&attribute_init_struct);
    mpu_region_enable();

    // /* configure the MPU attributes for FLASH */
    // region_init_struct.region_number         = MPU_REGION_NUMBER2;
    // region_init_struct.region_base_address   = 0x08000000U;
    // region_init_struct.region_limit_address  = 0x08001FE0U;
    // region_init_struct.access_permission     = MPU_REGION_ALL_RW;
    // region_init_struct.shareability          = MPU_ACCESS_NOT_SHAREABLE;
    // region_init_struct.instruction_exec      = MPU_INSTRUCTION_EXEC_PERMIT;
    // region_init_struct.attribute_index       = MPU_ATTRIBUTE_NUMBER1;
    // mpu_region_config(&region_init_struct);

    // attribute_init_struct.attribute_number   = MPU_ATTRIBUTE_NUMBER1;
    // attribute_init_struct.memory_type        = MPU_MEMORY_NORMAL;
    // attribute_init_struct.outer_attributes   = MPU_NORMAL_OUTER_WT_TRAN_RW_ALLOC;
    // attribute_init_struct.inner_attributes   = MPU_NORMAL_INNER_WT_TRAN_RW_ALLOC;
    // mpu_attribute_config(&attribute_init_struct);
    // mpu_region_enable();
    
    // /* configure the MPU attributes for FLASH */
    // region_init_struct.region_number         = MPU_REGION_NUMBER3;
    // region_init_struct.region_base_address   = 0x08002000U;
    // region_init_struct.region_limit_address  = 0x08002000U;
    // region_init_struct.access_permission     = MPU_REGION_PRIVILEGED_RW;
    // region_init_struct.shareability          = MPU_ACCESS_NOT_SHAREABLE;
    // region_init_struct.instruction_exec      = MPU_INSTRUCTION_EXEC_PERMIT;
    // region_init_struct.attribute_index       = MPU_ATTRIBUTE_NUMBER7;
    // mpu_region_config(&region_init_struct);

    // attribute_init_struct.attribute_number   = MPU_ATTRIBUTE_NUMBER7;
    // attribute_init_struct.memory_type        = MPU_MEMORY_NORMAL;
    // attribute_init_struct.outer_attributes   = MPU_NORMAL_OUTER_WT_TRAN_RW_ALLOC;
    // attribute_init_struct.inner_attributes   = MPU_NORMAL_INNER_WT_TRAN_RW_ALLOC;
    // mpu_attribute_config(&attribute_init_struct);
    // mpu_region_enable();

    /* enable the MPU */
    mpu_enable(MPU_MODE_PRIV_DEFAULT);
}

static void mem_init(void)
{
    sdram_init();
#if 0
    if (sram_test() == 0)
    {
        print_str("sdram fail.\n");
    }
#endif
}

void jump2kernel(addr_t cpio_start, addr_t cpio_end)
{
    SystemInit();
    // /* configure MPU */
    // mpu_config();
    uart_init();
    mem_init();
    // /* setup systick timer for 1000Hz interrupts */
    // if(SysTick_Config(SystemCoreClock / 1000U)) {
    //     /* capture error */
    //     while(1) {
    //     }
    // }
    // /* A memory management fault occurred */
    // *(uint32_t *)0x20002000U = 0x55555555U;
    // while(1) {
    print_str("system startup.\r\n");
    //     delay_1ms(1000);
    // }
    uint32_t jump_addr;

    if (((*(__IO uint32_t *)KERNEL_IMG_START_ADDR) & 0x2FFE0000) == CONFIG_SYS_DATA_ADDR) // 检查栈顶地址是否合法,即检查此段Flash中是否已有APP程序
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
