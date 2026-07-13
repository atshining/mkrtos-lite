cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} \
    -Werror \
    -Wno-unused-parameter \
    -Wno-unused-function \
    -Wno-unused-variable \
    -Wno-builtin-declaration-mismatch \
    -mfloat-abi=soft \
")

message(编译参数：${CMAKE_C_FLAGS})

# ================================================================
# 版本号自动注入 (git describe → version.h)
# ================================================================
# 尝试从 git tag 提取版本号
execute_process(
    COMMAND git describe --tags --always --dirty --abbrev=7
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
    OUTPUT_VARIABLE GIT_DESCRIBE
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NOT GIT_DESCRIBE)
    # 如果不在 git 仓库, 尝试读取 VERSION 文件
    if(EXISTS ${PROJECT_SOURCE_DIR}/VERSION)
        file(READ ${PROJECT_SOURCE_DIR}/VERSION GIT_DESCRIBE)
        string(STRIP ${GIT_DESCRIBE} GIT_DESCRIBE)
    else()
        set(GIT_DESCRIBE "v0.0.0-unknown")
    endif()
endif()

# 解析版本号
string(REGEX MATCH "^v?([0-9]+)\\.([0-9]+)\\.([0-9]+)" _ver_match "${GIT_DESCRIBE}")
if(_ver_match)
    set(VERSION_MAJOR ${CMAKE_MATCH_1})
    set(VERSION_MINOR ${CMAKE_MATCH_2})
    set(VERSION_PATCH ${CMAKE_MATCH_3})
else()
    set(VERSION_MAJOR 0)
    set(VERSION_MINOR 0)
    set(VERSION_PATCH 0)
endif()
math(EXPR VERSION_NUM "(${VERSION_MAJOR} << 16) | (${VERSION_MINOR} << 8) | ${VERSION_PATCH}")

# 导出为 CACHE 变量, 供 mkrtos_modules 打包脚本使用 (vermagic 检查)
set(MKRTOS_VERSION_NUM   ${VERSION_NUM}   CACHE INTERNAL "Kernel version number (vermagic)")
set(MKRTOS_GIT_DESCRIBE "${GIT_DESCRIBE}" CACHE INTERNAL "Kernel git describe string")

# 构建日期
string(TIMESTAMP BUILD_DATE "%Y-%m-%d %H:%M:%S" UTC)

# 生成 version.h
configure_file(
    ${PROJECT_SOURCE_DIR}/mkrtos_knl/inc/knl/version.h.in
    ${CMAKE_BINARY_DIR}/include/knl/version.h
    @ONLY
)
message(STATUS "MKRTOS version: ${GIT_DESCRIBE} (0x${VERSION_NUM})")

# cortex-m 系列处理器采用相同的内核arch
if(${CONFIG_ARCH} MATCHES "cortex-m")
    set(CONFIG_ARCH_STRIP "cortex-m")
endif()
# 导出为 CACHE 变量，供 mkrtos_modules 使用（架构相关头文件路径）
set(MKRTOS_ARCH_STRIP ${CONFIG_ARCH_STRIP} CACHE INTERNAL "Architecture subdirectory name")

# ================================================================
# HardTree 设备树编译 (.hts → mk_hardgen.h)
# ================================================================
find_package(Python3 COMPONENTS Interpreter REQUIRED)

set(DTS_INPUT  ${CMAKE_CURRENT_LIST_DIR}/arch/${CONFIG_ARCH_STRIP}/${CONFIG_BOARD_NAME}/dts/${CONFIG_BOARD_NAME}.hts)
set(HARDGEN_OUTPUT ${CMAKE_BINARY_DIR}/generated/mk_hardgen.h)

# 收集 HTC 编译器源文件列表（用于 DEPENDS）
file(GLOB_RECURSE HTC_SOURCES
    ${CMAKE_SOURCE_DIR}/mkrtos_tool/htc/*.py
)

add_custom_command(
    OUTPUT ${HARDGEN_OUTPUT}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/generated
    COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_SOURCE_DIR}/mkrtos_tool/htc_compile.py
        -i ${DTS_INPUT}
        -o ${HARDGEN_OUTPUT}
    DEPENDS ${DTS_INPUT} ${HTC_SOURCES}
        ${CMAKE_SOURCE_DIR}/mkrtos_tool/htc_compile.py
    COMMENT "HTC: Compiling device tree → mk_hardgen.h"
)

# 虚拟目标 — 所有库依赖此目标，确保设备树先生成
add_custom_target(hardgen DEPENDS ${HARDGEN_OUTPUT})

# 将生成目录加入 include path（驱动通过 #include "htree/..." 引用时能找到 mk_hardgen.h）
include_directories(${CMAKE_BINARY_DIR}/generated)



include_directories(
    ${CMAKE_CURRENT_LIST_DIR}/inc/
    ${CMAKE_CURRENT_LIST_DIR}/inc/knl/
    ${CMAKE_CURRENT_LIST_DIR}/inc/lib/
    ${CMAKE_CURRENT_LIST_DIR}/inc/fs/
    ${CMAKE_CURRENT_LIST_DIR}/arch/inc
    ${CMAKE_CURRENT_LIST_DIR}/test
    ${CMAKE_CURRENT_LIST_DIR}/arch/${CONFIG_ARCH_STRIP}/inc
    ${CMAKE_BINARY_DIR}/include   # 生成的头文件 (version.h 等)
)
add_subdirectory(arch)
add_subdirectory(src/knl)
add_subdirectory(src/lib)
add_subdirectory(src/drv)
add_subdirectory(src/ext)
add_subdirectory(src/fs)
add_subdirectory(src/shell)
if(CONFIG_NETWORK)
add_subdirectory(src/net)
endif()
if(CONFIG_KNL_TEST)
add_subdirectory(test)
endif()

	# 所有库依赖 hardgen（设备树头文件）
	add_dependencies(arch hardgen)
	add_dependencies(knl hardgen)
	add_dependencies(drv hardgen)

add_executable(mkrtos.elf
   ${deps}
   dummy.c
)

target_link_libraries(
    mkrtos.elf
    PUBLIC
    --whole-archive
    arch
    lib
    knl
    drv
    ext
    fs
    shell
    $<$<BOOL:${CONFIG_NETWORK}>:net>
    $<$<BOOL:${CONFIG_KNL_TEST}>:test_knl>
    ${GCC_LIB_PATH}/libgcc.a
    --no-whole-archive
)
add_dependencies(mkrtos.elf arch)
add_dependencies(mkrtos.elf knl)
add_dependencies(mkrtos.elf lib)
add_dependencies(mkrtos.elf drv)
add_dependencies(mkrtos.elf ext)
add_dependencies(mkrtos.elf fs)
add_dependencies(mkrtos.elf shell)
if(CONFIG_NETWORK)
add_dependencies(mkrtos.elf net)
endif()
if(CONFIG_KNL_TEST)
add_dependencies(mkrtos.elf test_knl)
endif()
# add_dependencies(mkrtos.elf test)

# ================================================================
# 链接脚本选择 — board-specific 优先，不存在则使用共享模板
# ================================================================
set(LINK_LDS_SRC_DEFAULT ${CMAKE_CURRENT_LIST_DIR}/arch/${CONFIG_ARCH_STRIP}/link.lds.S)
set(LINK_LDS_SRC_BOARD   ${CMAKE_CURRENT_LIST_DIR}/arch/${CONFIG_ARCH_STRIP}/${CONFIG_BOARD_NAME}/link.lds.S)
set(LINK_LDS_OUT         ${CMAKE_CURRENT_LIST_DIR}/arch/${CONFIG_ARCH_STRIP}/link.lds)

if(EXISTS ${LINK_LDS_SRC_BOARD})
    set(LINK_LDS_SRC ${LINK_LDS_SRC_BOARD})
    message(STATUS "Link script: board-specific (${CONFIG_BOARD_NAME}/link.lds.S)")
else()
    set(LINK_LDS_SRC ${LINK_LDS_SRC_DEFAULT})
    message(STATUS "Link script: shared (arch/${CONFIG_ARCH_STRIP}/link.lds.S)")
endif()

set_target_properties(mkrtos.elf PROPERTIES
LINK_FLAGS "-T ${LINK_LDS_OUT} -z max-page-size=0x1000 --gc-section ")

add_custom_target(
    link_file_dump ALL
    COMMAND
    ${CMAKE_C_COMPILER}
    -include ${CMAKE_BINARY_DIR}/autoconf.h
    -E -P -<${LINK_LDS_SRC}>
    ${LINK_LDS_OUT}
    DEPENDS ${CMAKE_BINARY_DIR}/autoconf.h
)
file(MAKE_DIRECTORY ${CMAKE_SOURCE_DIR}/build/output)
file(MAKE_DIRECTORY ${CMAKE_SOURCE_DIR}/build/output/cpio)
add_custom_target(
    mkrtos_dump ALL
    COMMAND
    ${CMAKE_OBJCOPY} -O binary -S mkrtos.elf mkrtos.bin
    COMMAND
    ${CMAKE_COMMAND} -E copy  mkrtos.bin ${CMAKE_SOURCE_DIR}/build/output/mkrtos
    COMMAND
    ${CMAKE_COMMAND} -E copy  mkrtos.elf ${CMAKE_SOURCE_DIR}/build/output/mkrtos.elf
    COMMAND
    ${CMAKE_SIZE} mkrtos.elf
)

add_dependencies(mkrtos.elf link_file_dump)
add_dependencies(mkrtos_dump mkrtos.elf)
add_dependencies(mkrtos_dump knl)
add_dependencies(mkrtos_dump arch)
add_dependencies(mkrtos_dump lib)

# install: 将 elf 和 bin 安装到 mkrtos_img/bin 目录
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/mkrtos.bin PROPERTIES GENERATED TRUE)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/mkrtos.bin
    ${CMAKE_CURRENT_BINARY_DIR}/mkrtos.elf
  DESTINATION ${CMAKE_SOURCE_DIR}/mkrtos_img/bin
)

# ================================================================
# 自动生成模块桩 (stub.S) — 内核编译完后从 exportSym section 提取
# ================================================================
if(CONFIG_MODULE)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(STUB_OUTPUT ${CMAKE_BINARY_DIR}/generated/stub.S)
    # 生成全部导出符号的桩 (--gc-section 去掉后每个 stub 仅 8 字节)
    # 全部 128 个导出符号 (import table 大小匹配)
    set(MODULE_STUB_SYMS "")
    add_custom_command(
        OUTPUT ${STUB_OUTPUT}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/generated
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/mkrtos_tool/module_pack/gen_stubs.py
            ${CMAKE_CURRENT_BINARY_DIR}/mkrtos.elf
            ${STUB_OUTPUT}
            ${MODULE_STUB_SYMS}
        DEPENDS mkrtos.elf
        COMMENT "Generating module stubs (${MODULE_STUB_SYMS})..."
    )
    add_custom_target(gen_module_stubs DEPENDS ${STUB_OUTPUT})
    add_dependencies(gen_module_stubs mkrtos.elf)
endif()
