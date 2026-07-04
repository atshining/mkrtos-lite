# shell 核心源文件（排除 shell_ext.c，不使用代理函数/参数自动转换功能）
set(shell_srcs
    src/shell.c
    src/shell_companion.c
    src/shell_cmd_list.c
    src/shell_ext.c
    port/shell_port.c
    klog_cmd.c
    module_cmd.c
)

add_library(shell STATIC ${shell_srcs})

# port 目录需要出现在 src 之前，确保编译器能找到移植层的 shell_cfg.h
target_include_directories(shell PUBLIC
    port
    src
)

# 强制预包含移植层 shell_cfg.h，确保所有 shell 源文件使用统一配置
# shell.h 通过 #include "shell_cfg.h" 引入默认配置，
# 预包含后 __SHELL_CFG_H__ 已定义，默认配置被跳过
target_compile_options(shell PRIVATE
    -include "${CMAKE_CURRENT_LIST_DIR}/port/shell_cfg.h"
)

# 链接 MKRTOS 内核头文件
target_include_directories(shell PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/../inc/knl
    ${CMAKE_CURRENT_LIST_DIR}/../inc/lib
    ${CMAKE_CURRENT_LIST_DIR}/../inc/fs
    ${CMAKE_CURRENT_LIST_DIR}/../arch/inc
    ${CMAKE_CURRENT_LIST_DIR}/../test
    ${CMAKE_CURRENT_LIST_DIR}/../arch/${CONFIG_ARCH_STRIP}/inc
)
