cmake_minimum_required(VERSION 3.13)

file(GLOB deps
    *.c
    *.S
)

add_library(fs STATIC ${deps})
target_include_directories(fs
    PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/
)
