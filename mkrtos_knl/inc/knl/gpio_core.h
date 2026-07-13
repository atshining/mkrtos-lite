/**
 * @file gpio_core.h
 * @author ATShining (1358745329@qq.com)
 * @brief GPIO 子系统核心接口 — 芯片抽象、chardev 集成、中断、快速模式
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

#include <types.h>
#include <slist.h>
#include <spinlock.h>
#include <chardev.h>
#include <ref.h>

/* ================================================================
 * 引脚编号与掩码
 * ================================================================ */

/** @brief 单端口最大引脚数（STM32 为 16） */
#define GPIO_PINS_PER_CHIP  16

/** @brief 将引脚号转为位掩码 */
#define GPIO_PIN_MASK(pin)  ((uint16_t)(1U << (pin)))

/* ================================================================
 * 引脚配置结构体（位域压缩，2 字节）
 * ================================================================ */

/**
 * @brief GPIO 引脚配置参数
 *
 * 字段值与 STM32 BSP GPIOMode_TypeDef / GPIOOType_TypeDef /
 * GPIOSpeed_TypeDef / GPIOPuPd_TypeDef 枚举保持兼容，
 * 可直接将 BSP 枚举值赋值给位域成员。
 *
 * 使用约束:
 *  - AF 模式: 必须设置有效的 af 编号 (0-15)
 *  - 模拟模式: pupd 应为 NOPULL，speed/otype 无意义
 */
typedef struct mk_gpio_pin_config
{
    uint16_t pin   : 4;   /**< 引脚编号 (0-15) */
    uint16_t mode  : 2;   /**< 模式: GPIO_Mode_IN/OUT/AF/AN */
    uint16_t otype : 1;   /**< 输出类型: GPIO_OType_PP/OD */
    uint16_t speed : 2;   /**< 速度: GPIO_Speed_2MHz/25MHz/50MHz/100MHz */
    uint16_t pupd  : 2;   /**< 上下拉: GPIO_PuPd_NOPULL/UP/DOWN */
    uint16_t af    : 4;   /**< 复用功能编号 (0-15)，仅 mode==AF 时有效 */
    uint16_t        : 1;   /**< 保留 */
} mk_gpio_pin_config_t;

/* ================================================================
 * 引脚值与端口值
 * ================================================================ */

/**
 * @brief 单引脚值（位域压缩，1 字节）
 *
 * pin 字段支持 0-127，覆盖未来扩展芯片 >32 引脚场景。
 */
typedef struct mk_gpio_pin_value
{
    uint8_t pin   : 7;   /**< 引脚编号 (0-127) */
    uint8_t value : 1;   /**< 值: 0 或 1 */
} mk_gpio_pin_value_t;

/**
 * @brief 端口值（16 位）
 */
typedef struct mk_gpio_port_value
{
    uint16_t value;      /**< 16 位端口值 */
} mk_gpio_port_value_t;

/* ================================================================
 * 中断触发类型
 * ================================================================ */

/** @brief 无触发（禁用中断） */
#define GPIO_INTR_TRIG_NONE     0
/** @brief 上升沿触发 */
#define GPIO_INTR_TRIG_RISING   1
/** @brief 下降沿触发 */
#define GPIO_INTR_TRIG_FALLING  2
/** @brief 双边沿触发 */
#define GPIO_INTR_TRIG_BOTH     3

/**
 * @brief 中断配置
 */
typedef struct mk_gpio_intr_config
{
    uint8_t pin;      /**< 引脚编号 (0-15) */
    uint8_t trigger;  /**< 触发类型: GPIO_INTR_TRIG_* */
} mk_gpio_intr_config_t;

/* ================================================================
 * GPIO 芯片与驱动操作接口
 * ================================================================ */

/* 前向声明 */
typedef struct mk_gpio_chip     mk_gpio_chip_t;
typedef struct mk_gpio_chip_ops mk_gpio_chip_ops_t;

/**
 * @brief GPIO 驱动必须实现的硬件操作接口
 */
struct mk_gpio_chip_ops
{
    /**
     * @brief 硬件初始化（RCC 时钟使能等）
     * @return 0 成功，负值失败
     */
    int  (*init)(mk_gpio_chip_t *chip);

    /**
     * @brief 硬件去初始化
     */
    void (*deinit)(mk_gpio_chip_t *chip);

    /**
     * @brief 配置单个引脚
     *
     * 应用 pin_cfg 中的 mode/otype/speed/pupd/af 到硬件。
     *
     * @param chip GPIO 芯片
     * @param cfg  引脚配置（含 pin 字段指定目标引脚）
     * @return 0 成功，负值失败
     */
    int  (*configure_pin)(mk_gpio_chip_t *chip, const mk_gpio_pin_config_t *cfg);

    /**
     * @brief 写单个引脚输出值
     * @param pin   引脚编号
     * @param value 0=低电平, 非0=高电平
     * @return 0 成功，负值失败
     */
    int  (*write_pin)(mk_gpio_chip_t *chip, uint8_t pin, uint8_t value);

    /**
     * @brief 读单个引脚输入值
     * @param pin   引脚编号
     * @param value 输出：读取值 (0/1)
     * @return 0 成功，负值失败
     */
    int  (*read_pin)(mk_gpio_chip_t *chip, uint8_t pin, uint8_t *value);

    /**
     * @brief 翻转单个引脚输出
     * @param pin 引脚编号
     * @return 0 成功，负值失败
     */
    int  (*toggle_pin)(mk_gpio_chip_t *chip, uint8_t pin);

    /**
     * @brief 写整个端口输出数据寄存器
     * @param value 16 位端口值
     * @return 0 成功，负值失败
     */
    int  (*write_port)(mk_gpio_chip_t *chip, uint16_t value);

    /**
     * @brief 读整个端口输入数据寄存器
     * @param value 输出：16 位端口值
     * @return 0 成功，负值失败
     */
    int  (*read_port)(mk_gpio_chip_t *chip, uint16_t *value);

    /**
     * @brief 启用引脚中断
     *
     * 配置 EXTI 线、触发沿、NVIC，使能中断。
     *
     * @param chip    GPIO 芯片
     * @param pin     引脚编号 (0-15)
     * @param trigger 触发类型 (GPIO_INTR_TRIG_*)
     * @return 0 成功，负值失败
     */
    int  (*intr_enable)(mk_gpio_chip_t *chip, uint8_t pin, uint8_t trigger);

    /**
     * @brief 禁用引脚中断
     *
     * 禁用指定引脚的中断。若该 EXTI 线无其他芯片使用则释放 IRQ。
     *
     * @param chip GPIO 芯片
     * @param pin  引脚编号 (0-15)
     * @return 0 成功，负值失败
     */
    int  (*intr_disable)(mk_gpio_chip_t *chip, uint8_t pin);

    /**
     * @brief 设置快速模式（可选实现）
     *
     * 快速模式启用后，ioctl 路径跳过 spinlock 和参数校验。
     * 驱动侧通常无需额外硬件配置。
     *
     * @param enabled 1=启用, 0=禁用
     * @return 0 成功，负值失败
     */
    int  (*set_fast_mode)(mk_gpio_chip_t *chip, int enabled);

    /**
     * @brief 厂商自定义 ioctl（可选实现）
     *
     * gpio_core 未识别的 ioctl 命令会透传到此回调。
     * 若驱动无需自定义 ioctl，设为 NULL 即可（返回 -ENOSYS）。
     *
     * @param chip GPIO 芯片
     * @param cmd  ioctl 命令号（>= 0x60 建议作为厂商扩展区）
     * @param arg  用户态参数指针
     * @return >=0 成功，负值失败（-ENOSYS 表示不支持该命令）
     */
    int  (*ioctl)(mk_gpio_chip_t *chip, int cmd, void *arg);
};

/**
 * @brief GPIO 芯片实例
 *
 * 每个 GPIO 端口（GPIOA~GPIOI）对应一个芯片实例。
 * 内嵌 chardev 通过 devfs 暴露为 /dev/gpioA 等设备节点。
 */
struct mk_gpio_chip
{
    mk_slist_head_t           node;          /**< 全局芯片链表节点 */
    uint8_t                chip_id;       /**< 芯片编号 (0=A, 1=B, ..., 8=I) */
    uint8_t                flags;         /**< 标志位: bit0=fast_mode */
    const char            *name;          /**< 芯片名称 ("gpioA"/"gpioB"/...) */
    void                  *hw_base;       /**< 硬件基址 (GPIO_TypeDef*) */
    void                  *driver_priv;   /**< 驱动私有数据 */
    const mk_gpio_chip_ops_t *ops;           /**< 硬件操作接口 */
    mk_spinlock_t             lock;          /**< 芯片操作锁 */
    mk_ref_counter_t          ref;           /**< 引用计数 */
    mk_gpio_pin_config_t      pin_cfgs[GPIO_PINS_PER_CHIP]; /**< 引脚配置缓存 */
    uint16_t               intr_pending;  /**< 中断待处理位掩码 */
    mk_chardev_t              dev;           /**< 嵌入式字符设备 */
};

/** @brief flags 位定义 */
#define GPIO_CHIP_FLAG_FAST_MODE  0x01

/* ================================================================
 * GPIO 核心 API
 * ================================================================ */

/**
 * @brief 注册 GPIO 芯片
 *
 * 验证参数，初始化同步对象，注册内嵌的 chardev，加入全局芯片列表。
 * 重复 chip_id 或 name 返回 -EEXIST。
 * 内部持有 gpio_chip_list_lock mutex 保护链表并发访问。
 *
 * @param chip GPIO 芯片指针
 * @return 0 成功，负值失败
 */
int mk_gpio_chip_register(mk_gpio_chip_t *chip);

/**
 * @brief 按 chip_id 查找芯片
 *
 * 内部持有 gpio_chip_list_lock mutex 保护链表遍历，
 * 成功时递增引用计数。调用者使用完毕后必须调用 mk_gpio_chip_put。
 *
 * @param chip_id 芯片编号 (0=A, 1=B, ...)
 * @return 找到返回芯片指针，否则 NULL
 */
mk_gpio_chip_t *mk_gpio_chip_find(int chip_id);

/**
 * @brief 按名称查找芯片
 *
 * 内部持有 gpio_chip_list_lock mutex 保护链表遍历，
 * 成功时递增引用计数。调用者使用完毕后必须调用 mk_gpio_chip_put。
 *
 * @param name 芯片名称 ("gpioA"/"gpioB"/...)
 * @return 找到返回芯片指针，否则 NULL
 */
mk_gpio_chip_t *gpio_chip_find_by_name(const char *name);

/**
 * @brief 注销 GPIO 芯片
 *
 * 从全局芯片列表中移除芯片并注销内嵌 chardev。
 * 调用者需确保引用计数为 0（所有 _put 已调用）。
 *
 * @param chip GPIO 芯片指针
 * @return 0 成功，负值失败
 */
int mk_gpio_chip_unregister(mk_gpio_chip_t *chip);

/**
 * @brief 释放 GPIO 芯片引用
 *
 * 对应 mk_gpio_chip_find/gpio_chip_find_by_name 获取的引用。
 * 每次 find 调用成功后必须配对调用 put。
 *
 * @param chip GPIO 芯片指针（可为 NULL）
 */
void mk_gpio_chip_put(mk_gpio_chip_t *chip);

/**
 * @brief ISR 通知：引脚中断事件
 *
 * 由驱动 ISR 调用。设置芯片 intr_pending 位并唤醒 poll 等待者。
 * 使用 chip->lock spinlock 保护 intr_pending 的并发访问（ISR 与线程间）。
 * 若唤醒的线程优先级更高，返回 TRUE 提示调用者触发上下文切换。
 *
 * @param chip GPIO 芯片指针
 * @param pin  触发中断的引脚编号
 * @return TRUE  至少有一个等待者被唤醒
 * @return FALSE 无等待者
 */
bool_t mk_gpio_chip_intr_notify(mk_gpio_chip_t *chip, uint8_t pin);

/* ================================================================
 * 快速模式函数
 *
 * 快速模式下直接操作硬件寄存器，无锁、无校验、无间接调用开销，
 * 适用于位脉冲和高速引脚翻转场景。
 *
 * 使用前必须：
 * 1. 通过 gpio_chip_find_by_name() 获取 chip 指针
 * 2. 调用 MK_GPIO_IOC_SET_FAST 启用快速模式
 * 3. 包含对应驱动的 fast 头文件（如 gpio_stm32_fast.h）
 *
 * 声明由各驱动的 fast 头文件提供（static inline）。
 * ================================================================ */

/* ================================================================
 * GPIO ioctl 命令
 *
 * 编码空间规划:
 *   0x10-0x1F: 引脚配置类
 *   0x20-0x2F: 引脚读写类
 *   0x30-0x3F: 端口操作类
 *   0x40-0x4F: 中断控制类
 *   0x50-0x5F: 快速模式
 * ================================================================ */

/**
 * @brief 设置引脚配置
 * @arg const mk_gpio_pin_config_t* 引脚配置（含 pin 字段指定目标引脚）
 */
#define MK_GPIO_IOC_SET_PIN_CONFIG  0x10

/**
 * @brief 获取引脚配置（从缓存读取）
 * @arg mk_gpio_pin_config_t* 输入：pin 字段指定引脚; 输出：完整配置
 */
#define MK_GPIO_IOC_GET_PIN_CONFIG  0x11

/**
 * @brief 写单个引脚（置高/置低）
 * @arg const mk_gpio_pin_value_t* 引脚编号和值
 */
#define MK_GPIO_IOC_WRITE_PIN       0x20

/**
 * @brief 读单个引脚输入值
 * @arg mk_gpio_pin_value_t* 输入：pin 指定引脚; 输出：value 写入读取值
 */
#define MK_GPIO_IOC_READ_PIN        0x21

/**
 * @brief 翻转单个引脚
 * @arg const uint8_t* 引脚编号 (0-15)
 */
#define MK_GPIO_IOC_TOGGLE_PIN      0x22

/**
 * @brief 写整个端口 (16 位值)
 * @arg const mk_gpio_port_value_t* 写入值
 */
#define MK_GPIO_IOC_WRITE_PORT      0x30

/**
 * @brief 读整个端口输入数据
 * @arg mk_gpio_port_value_t* 输出端口值
 */
#define MK_GPIO_IOC_READ_PORT       0x31

/**
 * @brief 启用引脚中断
 * @arg const mk_gpio_intr_config_t* 中断配置（引脚 + 触发沿）
 */
#define MK_GPIO_IOC_INTR_ENABLE      0x40

/**
 * @brief 禁用引脚中断
 * @arg const uint8_t* 引脚编号 (0-15)
 */
#define MK_GPIO_IOC_INTR_DISABLE     0x41

/**
 * @brief 获取并清除中断待处理位掩码
 *
 * 读取后自动清除 pending 位（边沿触发语义）。
 * 用户可通过 poll(POLLIN) 等待中断事件，然后调用此 ioctl 确定具体引脚。
 *
 * @arg uint16_t* 输出：中断待处理位掩码（bit N = 引脚 N 有中断）
 */
#define MK_GPIO_IOC_INTR_GET_PENDING 0x42

/**
 * @brief 设置快速模式
 *
 * 快速模式下 ioctl 路径跳过 spinlock 和参数校验，直接操作硬件。
 * 也可配合 gpio_fast_* inline 函数进行零开销寄存器访问。
 *
 * @arg const int* 0=正常模式（带锁）, 1=快速模式（无锁）
 */
#define MK_GPIO_IOC_SET_FAST        0x50

/**
 * @brief 获取快速模式状态
 * @arg int* 0=正常模式, 1=快速模式
 */
#define MK_GPIO_IOC_GET_FAST        0x51
