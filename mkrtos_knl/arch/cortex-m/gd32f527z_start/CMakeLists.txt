cmake_minimum_required(VERSION 3.13)

# GD32F527ZST7 (Cortex-M33) 板级支持库
# GD32 固件库位于 mkrtos_bsp/，按“不修改 bsp”约定仅只读引用（glob 编译）。

set(GD32_SDK ${CMAKE_SOURCE_DIR}/mkrtos_bsp/GD32/GD32F527_Firmware_Library_V1.4.0/Firmware)

# 板级文件（entry.S、本目录 *.c）
file(GLOB board_local
    ${CMAKE_CURRENT_LIST_DIR}/*.c
    ${CMAKE_CURRENT_LIST_DIR}/*.S
)

# GD32 CMSIS 系统文件 — 已拷贝到板目录 system_gd32f527zst7.c（修改 VTOR 偏移），由 file(GLOB *.c) 自动拾取
# 需要在用到的 GD32 标准外设库源（GPIO/UART/Flash/SPI + 系统依赖）
set(gd32_periph
    ${GD32_SDK}/GD32F527_standard_peripheral/Source/gd32f527_rcu.c
    ${GD32_SDK}/GD32F527_standard_peripheral/Source/gd32f527_gpio.c
    ${GD32_SDK}/GD32F527_standard_peripheral/Source/gd32f527_syscfg.c
    ${GD32_SDK}/GD32F527_standard_peripheral/Source/gd32f527_exti.c
    ${GD32_SDK}/GD32F527_standard_peripheral/Source/gd32f527_usart.c
    ${GD32_SDK}/GD32F527_standard_peripheral/Source/gd32f527_spi.c
    ${GD32_SDK}/GD32F527_standard_peripheral/Source/gd32f527_fmc.c
    ${GD32_SDK}/GD32F527_standard_peripheral/Source/gd32f527_dma.c
    ${GD32_SDK}/GD32F527_standard_peripheral/Source/gd32f527_pmu.c
    ${GD32_SDK}/GD32F527_standard_peripheral/Source/gd32f527_misc.c
)

add_library(board STATIC
    ${board_local}
    ${gd32_periph}
)

# GD32F527 设备选择宏（gd32f527.h 要求）；PUBLIC 传播到 arch 库
target_compile_definitions(board PUBLIC GD32F527)

# FPU 控制 — SystemInit 中的 FPU 使能由 Kconfig CONFIG_CPU_HAS_FPU 驱动
# (见 system_gd32f527zst7.c 中修改)
# __FPU_PRESENT / __FPU_USED 由 gd32f527.h / core_cm33.h 根据芯片自动定义，
# 不在 CMake 重复定义以避免与 CMSIS 头冲突。

target_include_directories(board
    PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/
    ${GD32_SDK}/CMSIS
    ${GD32_SDK}/CMSIS/GD/GD32F527/Include
    ${GD32_SDK}/GD32F527_standard_peripheral/Include
)
