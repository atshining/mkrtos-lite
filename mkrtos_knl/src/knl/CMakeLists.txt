cmake_minimum_required(VERSION 3.13)

file(GLOB deps
    mpu/*.c
    *.c
    *.S
)
list(REMOVE_ITEM deps ${CMAKE_CURRENT_LIST_DIR}/link.lds.S)

add_library(knl STATIC ${deps})
target_include_directories(knl
    PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/
    ${CMAKE_SOURCE_DIR}/mkrtos_boot/inc       # upgrade_flags.h
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/src/shell/src   # shell.h
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/src/shell/port  # shell_cfg.h
)