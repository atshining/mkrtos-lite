cmake_minimum_required(VERSION 3.13)

add_subdirectory(${CONFIG_BOARD_NAME})

file(GLOB deps
    CmBacktrace/cm_backtrace/cm_backtrace.c
    *.c
    *.S
)
list(REMOVE_ITEM deps ${CMAKE_CURRENT_LIST_DIR}/link.lds.S)

add_library(arch STATIC ${deps})
target_link_libraries(arch PUBLIC board)

target_include_directories(arch
    PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/
    ${CMAKE_CURRENT_LIST_DIR}/${CONFIG_BOARD_NAME}
    ${CMAKE_CURRENT_LIST_DIR}/CmBacktrace/cm_backtrace
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc/fs/
)