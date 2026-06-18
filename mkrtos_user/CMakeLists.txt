cmake_minimum_required(VERSION 3.13)

# ================================================================
# 编译时从内核拷贝共享头文件到用户态 inc/sys/
# ================================================================

set(KNL_SYS_DIR  ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc/sys)
set(USER_SYS_DIR ${CMAKE_CURRENT_LIST_DIR}/inc/sys)
set(SYSCALL_NR_H ${USER_SYS_DIR}/syscall_nr.h)

add_custom_command(
    OUTPUT  ${SYSCALL_NR_H}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${KNL_SYS_DIR}/syscall_nr.h
        ${SYSCALL_NR_H}
    DEPENDS ${KNL_SYS_DIR}/syscall_nr.h
    COMMENT "Copying syscall_nr.h from kernel to user space"
)

add_custom_target(copy_kernel_headers DEPENDS ${SYSCALL_NR_H})

# ================================================================
# 用户态 syscall 框架 — 静态库
# ================================================================

add_library(mkrtos_user STATIC
    ${CMAKE_CURRENT_LIST_DIR}/lib/errno.c
)

# 编译前先拷贝头文件
add_dependencies(mkrtos_user copy_kernel_headers)

# 目标级编译选项 (不影响其他 target)
target_compile_options(mkrtos_user PRIVATE -Os -ffreestanding)

# 公共头文件路径 (使用者自动继承)
target_include_directories(mkrtos_user PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/inc
)
