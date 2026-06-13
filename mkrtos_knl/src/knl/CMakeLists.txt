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
)