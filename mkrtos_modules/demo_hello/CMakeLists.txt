#
# demo_hello/CMakeLists.txt — 单模块构建模板
#
# 编译为 PIC ELF → objcopy .bin → module_pack.py .mod → install
#

cmake_minimum_required(VERSION 3.13)

set(MOD_NAME hello)

add_executable(${MOD_NAME}.elf hello.c ${CMAKE_BINARY_DIR}/generated/stub.S)
set_source_files_properties(${CMAKE_BINARY_DIR}/generated/stub.S PROPERTIES GENERATED TRUE)
add_dependencies(${MOD_NAME}.elf gen_module_stubs)

# 内核头文件路径 (与内核构建完全一致)
target_include_directories(${MOD_NAME}.elf PRIVATE
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc/knl
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc/lib
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/inc/fs
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/arch/inc
    ${CMAKE_SOURCE_DIR}/mkrtos_knl/arch/${MKRTOS_ARCH_STRIP}/inc
    ${CMAKE_BINARY_DIR}/include
)

# PIC 编译 (位置无关代码)
target_compile_options(${MOD_NAME}.elf PRIVATE
    -fPIC -fPIE -fpic -fpie -fno-merge-constants -fno-section-anchors
    -msingle-pic-base -mno-pic-data-is-text-relative
    -mthumb -nostdlib -ffreestanding
)

# PIE 链接 + emit-relocs (保留重定位信息)
target_link_options(${MOD_NAME}.elf PRIVATE
    -T ${CMAKE_CURRENT_SOURCE_DIR}/../module.lds
    -pie --emit-relocs --unresolved-symbols=ignore-all -no-dynamic-linker -nostdlib
)

# 添加 libgcc (提供 __aeabi_* 等运行时函数)
find_library(GCC_LIB gcc
    PATHS ${GCC_LIB_PATH}
    NO_DEFAULT_PATH
)
if(GCC_LIB)
    target_link_libraries(${MOD_NAME}.elf PUBLIC ${GCC_LIB})
endif()

find_package(Python3 COMPONENTS Interpreter)

if(NOT Python3_FOUND)
    message(FATAL_ERROR "Python3 is required for module_pack.py")
endif()

# 构建后步骤: .elf → .bin → .mod → install
add_custom_command(TARGET ${MOD_NAME}.elf POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary -S
        $<TARGET_FILE:${MOD_NAME}.elf>
        ${CMAKE_CURRENT_BINARY_DIR}/${MOD_NAME}.bin
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_SOURCE_DIR}/mkrtos_tool/module_pack/module_pack.py
        $<TARGET_FILE:${MOD_NAME}.elf>
        ${CMAKE_CURRENT_BINARY_DIR}/${MOD_NAME}.bin
        ${CMAKE_CURRENT_BINARY_DIR}/${MOD_NAME}.mod
        ${MOD_NAME}
        --version ${MKRTOS_VERSION_NUM}
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_BINARY_DIR}/${MOD_NAME}.mod
        ${CMAKE_SOURCE_DIR}/mkrtos_img/app/${MOD_NAME}.mod
    COMMENT "Packing ${MOD_NAME}.mod..."
)

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/${MOD_NAME}.mod
    DESTINATION ${CMAKE_SOURCE_DIR}/mkrtos_img/app)
