cmake_minimum_required(VERSION 3.13)

file(GLOB deps
    *.c
    *.S
)
add_library(test_knl STATIC ${deps})
target_include_directories(test_knl PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/
    ${CMAKE_SOURCE_DIR}/mkrtos_boot/inc   # upgrade_flags.h
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc/knl/
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc/lib/
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc/fs/
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/arch/cortex-m
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/arch/cortex-m/netduino2
    ${CMAKE_SOURCE_DIR}/mkrtos_bsp/STM32/STM32F2xx_StdPeriph_Lib_V1.1.0/Libraries/STM32F2xx_StdPeriph_Driver/inc
    ${CMAKE_SOURCE_DIR}/mkrtos_bsp/STM32/STM32F2xx_StdPeriph_Lib_V1.1.0/Libraries/CMSIS/Include
    ${CMAKE_SOURCE_DIR}/mkrtos_bsp/STM32/STM32F2xx_StdPeriph_Lib_V1.1.0/Libraries/CMSIS/Device/ST/STM32F2xx/Include
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/src/fs/
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/src/fs/littlefs/
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/src/fs/littlefs/bd/
)
target_compile_definitions(test_knl PRIVATE
    LFS_DEFINES=littlefs_port.h
)
