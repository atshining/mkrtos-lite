cmake_minimum_required(VERSION 3.13)

file(GLOB 
    deps 
    *.c 
    # libfdt/lib/contrib/*.c
)

add_library(lib STATIC ${deps})
target_include_directories(
    lib
    PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/
)
