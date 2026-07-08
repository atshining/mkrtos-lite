cmake_minimum_required(VERSION 3.13)
# 仅收集 .c 和显式列出的 .S 文件，排除 link.lds.S / link_sel.lds.S（链接脚本模板）
file(GLOB bsp_c_srcs *.c)
set(bsp_asm_srcs startup_gd32f527.S)
add_library(boot_bsp STATIC ${bsp_c_srcs} ${bsp_asm_srcs})
target_include_directories(boot_bsp PUBLIC ${CMAKE_CURRENT_LIST_DIR}/)
