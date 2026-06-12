cmake_minimum_required(VERSION 3.13)
set(CMAKE_C_COMPILER_WORKS TRUE)
set(CMAKE_CXX_COMPILER_WORKS TRUE)
SET(CMAKE_SYSTEM_NAME mkrtos) 
set(CMAKE_SYSTEM_PROCESSOR arm)

# 包含项目配置文件
include(project_config.cmake)

# 包含工具链设置文件
include(setting.cmake)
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

execute_process(
    COMMAND sh build.sh
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}/mkrtos_user/server/fs/appfs/src
    COMMAND_ECHO STDOUT
)

set(code_version ${BRANCH}-${COMMIT} CACHE STRING " " FORCE)
set(compile_time "${DATE} ${TIME}" CACHE STRING " " FORCE)
message(=======code_version :${code_version})
message(=======compile_time :${compile_time})

add_subdirectory(mkrtos_bootstrap)
add_subdirectory(mkrtos_knl)
if ((NOT DEFINED CONFIG_MMU) OR (CONFIG_MMU STREQUAL "n"))
    add_subdirectory(mkrtos_img)
endif()
add_subdirectory(mkrtos_user)
