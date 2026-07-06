cmake_minimum_required(VERSION 3.13)
set(CMAKE_C_COMPILER_WORKS TRUE)
set(CMAKE_CXX_COMPILER_WORKS TRUE)
SET(CMAKE_SYSTEM_NAME mkrtos)
set(CMAKE_SYSTEM_PROCESSOR arm)

# 默认编译类型为 Debug（向后兼容）
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type: Debug or Release" FORCE)
    message(STATUS "CMAKE_BUILD_TYPE not set, defaulting to Debug")
endif()
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")

# 包含项目配置文件

# 包含工具链设置文件
include(setting.cmake)
include(project_config.cmake)
enable_language(ASM C CXX)
project(mkrtos)

execute_process(
    COMMAND date +%Y-%m-%d
    OUTPUT_VARIABLE DATE
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
execute_process(
    COMMAND date +%H:%M:%S
    OUTPUT_VARIABLE TIME
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
execute_process(
    COMMAND git rev-parse --short HEAD
    OUTPUT_VARIABLE COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
execute_process(
    COMMAND git rev-parse --abbrev-ref HEAD
    OUTPUT_VARIABLE BRANCH
    OUTPUT_STRIP_TRAILING_WHITESPACE
)

# execute_process(
#     COMMAND sh build.sh
#     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/mkrtos_user/server/fs/appfs/src
#     COMMAND_ECHO STDOUT
# )

set(code_version ${BRANCH}-${COMMIT} CACHE STRING " " FORCE)
set(compile_time "${DATE} ${TIME}" CACHE STRING " " FORCE)
message(=======code_version :${code_version})
message(=======compile_time :${compile_time})

add_subdirectory(mkrtos_boot)
add_subdirectory(mkrtos_knl)
#     add_subdirectory(mkrtos_img)
add_subdirectory(mkrtos_user)
add_subdirectory(mkrtos_modules)

# ================================================================
# 宿主机工具（使用系统编译器，非交叉编译器）
# 使用 ExternalProject 隔离编译环境，避免继承交叉编译器设置
# 构建产物输出到: ${CMAKE_BINARY_DIR}/tools/bin/appfs_pack
# ================================================================
include(ExternalProject)

ExternalProject_Add(appfs_pack_tool
    SOURCE_DIR  ${CMAKE_SOURCE_DIR}/mkrtos_tool/appfs_pack
    BINARY_DIR  ${CMAKE_BINARY_DIR}/tools/appfs_pack
    INSTALL_DIR ${CMAKE_BINARY_DIR}/tools
    CMAKE_ARGS
        -DCMAKE_C_COMPILER=/usr/bin/cc
        -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
    BUILD_ALWAYS OFF
    INSTALL_COMMAND
        ${CMAKE_COMMAND} --install <BINARY_DIR> --config Release
)

# 将宿主机工具加入默认构建（make all 时一并编译）
add_custom_target(host_tools ALL DEPENDS appfs_pack_tool)
