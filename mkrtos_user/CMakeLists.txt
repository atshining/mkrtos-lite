cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} \
-fPIC -fPIE -n -pie -fpie -fpic -msingle-pic-base -mno-pic-data-is-text-relative \
\
" )
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} \
-fPIC -fPIE -n -pie -fpie -fpic -msingle-pic-base -mno-pic-data-is-text-relative \
\
" )
set(CMAKE_ASM_FLAGS "${CMAKE_ASM_FLAGS} \
-fPIC -fPIE -n -pie -fpie -fpic -msingle-pic-base -mno-pic-data-is-text-relative \
\
" )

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
# 收集各模块源文件
# ================================================================

# CRT 运行时启动 (从 lib/ 迁移)
set(CRT_SRCS
    ${CMAKE_CURRENT_LIST_DIR}/src/crt/start.S
    ${CMAKE_CURRENT_LIST_DIR}/src/crt/start.c
    ${CMAKE_CURRENT_LIST_DIR}/src/crt/reloc.c
    ${CMAKE_CURRENT_LIST_DIR}/src/crt/errno.c
    ${CMAKE_CURRENT_LIST_DIR}/src/crt/assert.c
)

# 内部支持文件
set(INTERNAL_SRCS
    ${CMAKE_CURRENT_LIST_DIR}/src/internal/libc.c
)

# musl 移植模块
file(GLOB STRING_SRCS  ${CMAKE_CURRENT_LIST_DIR}/src/string/*.c)
file(GLOB CTYPE_SRCS   ${CMAKE_CURRENT_LIST_DIR}/src/ctype/*.c)
file(GLOB STDLIB_SRCS  ${CMAKE_CURRENT_LIST_DIR}/src/stdlib/*.c)
file(GLOB MATH_SRCS    ${CMAKE_CURRENT_LIST_DIR}/src/math/*.c)
file(GLOB MALLOC_SRCS  ${CMAKE_CURRENT_LIST_DIR}/src/malloc/*.c)
file(GLOB STDIO_SRCS   ${CMAKE_CURRENT_LIST_DIR}/src/stdio/*.c)
file(GLOB TIME_SRCS     ${CMAKE_CURRENT_LIST_DIR}/src/time/*.c)
file(GLOB PTHREAD_SRCS  ${CMAKE_CURRENT_LIST_DIR}/src/pthread/*.c)
file(GLOB SIGNAL_SRCS  ${CMAKE_CURRENT_LIST_DIR}/src/signal/*.c)
file(GLOB NET_SRCS      ${CMAKE_CURRENT_LIST_DIR}/src/net/*.c)

# ================================================================
# 用户态 libc 静态库
# ================================================================

add_library(c STATIC
    ${CRT_SRCS}
    ${INTERNAL_SRCS}
    ${STRING_SRCS}
    ${CTYPE_SRCS}
    ${STDLIB_SRCS}
    ${MATH_SRCS}
    ${NET_SRCS}
    ${MALLOC_SRCS}
    ${STDIO_SRCS}
    ${TIME_SRCS}
    ${PTHREAD_SRCS}
    ${SIGNAL_SRCS}
)

# 编译前先拷贝头文件
add_dependencies(c copy_kernel_headers)

# 目标级编译选项
target_compile_options(c PRIVATE
    -ffreestanding -fno-math-errno
    -Wno-sign-compare -Wno-unused-parameter
    -Wno-maybe-uninitialized -Wno-unused-but-set-variable
    -Wno-unknown-pragmas
)

# 公共头文件路径 (使用 libc.a 的 target 自动继承)
target_include_directories(c PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/inc
)

# 内部头文件路径 (仅编译 libc 时可见)
# arch 子目录：cortex-m4 → cortex-m, cortex-m3 → cortex-m
if(${CONFIG_ARCH} MATCHES "cortex-m")
    set(USER_ARCH_DIR "cortex-m")
else()
    set(USER_ARCH_DIR ${CONFIG_ARCH})
endif()
target_include_directories(c PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src/internal
    ${CMAKE_CURRENT_LIST_DIR}/src/malloc
    ${CMAKE_CURRENT_LIST_DIR}/src/pthread
    ${CMAKE_CURRENT_LIST_DIR}/arch/${USER_ARCH_DIR}
)

add_subdirectory(test)
add_subdirectory(demo/spawn_child)
add_subdirectory(demo/spawn_parent)
add_subdirectory(demo/fault_test)
add_subdirectory(demo/benchmark)
