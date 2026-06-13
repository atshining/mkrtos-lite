cmake_minimum_required(VERSION 3.13)

file(GLOB deps
    *.c
    *.S
)
add_library(test STATIC ${deps})
target_include_directories(test PUBLIC ${CMAKE_CURRENT_LIST_DIR}/)
