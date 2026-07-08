cmake_minimum_required(VERSION 3.13)

file(GLOB deps
    *.c
    *.S
)
add_library(drv STATIC ${deps})
# 继承 board 库的 PUBLIC include 路径（CMSIS/SoC 头文件），
# 使共享驱动（w25qxx 等）可访问板卡 SDK 头文件
target_link_libraries(drv PUBLIC board)
target_include_directories(drv
    PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/
)
