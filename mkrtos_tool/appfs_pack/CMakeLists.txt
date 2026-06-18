# AppFS 镜像打包工具 — 宿主机编译
cmake_minimum_required(VERSION 3.10)
project(appfs_pack C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_executable(appfs_pack
    appfs_pack.c
)

target_include_directories(appfs_pack PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# 安装到 CMAKE_INSTALL_PREFIX/bin（供顶层 ExternalProject 收集）
install(TARGETS appfs_pack RUNTIME DESTINATION bin)

# ================================================================
# 回归测试
# ================================================================

enable_testing()

add_test(
    NAME appfs_pack_roundtrip
    COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/test_roundtrip.sh $<TARGET_FILE:appfs_pack>
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)
