cmake_minimum_required(VERSION 3.13)

add_subdirectory(${CONFIG_BOARD_NAME})

file(GLOB deps
    CmBacktrace/cm_backtrace/cm_backtrace.c
    *.c
    *.S
)
list(REMOVE_ITEM deps ${CMAKE_CURRENT_LIST_DIR}/link.lds.S)
# 排除板级链接脚本模板（不作为编译源文件）
if(EXISTS ${CMAKE_CURRENT_LIST_DIR}/${CONFIG_BOARD_NAME}/link.lds.S)
    list(REMOVE_ITEM deps ${CMAKE_CURRENT_LIST_DIR}/${CONFIG_BOARD_NAME}/link.lds.S)
endif()

# 板级设备驱动（各板卡可选提供 drv/ 子目录）
file(GLOB board_drv_srcs
    ${CMAKE_CURRENT_LIST_DIR}/${CONFIG_BOARD_NAME}/drv/*.c
    ${CMAKE_CURRENT_LIST_DIR}/${CONFIG_BOARD_NAME}/drv/*.S
)
list(APPEND deps ${board_drv_srcs})

add_library(arch STATIC ${deps})
target_link_libraries(arch PUBLIC board)

# CCM4211 SDK type.h 定义 TRUE/FALSE 与 mkrtos types.h 冲突 — 抑制错误
if (CONFIG_BOARD_ATS_HMI_80480_001)
    target_compile_options(arch PRIVATE -Wno-error=cpp)
endif()

target_include_directories(arch
    PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/
    ${CMAKE_CURRENT_LIST_DIR}/${CONFIG_BOARD_NAME}
    ${CMAKE_CURRENT_LIST_DIR}/${CONFIG_BOARD_NAME}/drv
    ${CMAKE_CURRENT_LIST_DIR}/CmBacktrace/cm_backtrace
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc/fs/
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/src/net/netif
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/src/net/port
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/src/net/lwip/src/include
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/src/net/lwip/src/include/lwip
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/src/net/lwip/src/include/netif
)