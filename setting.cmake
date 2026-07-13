set(CMAKE_TOOLCHAIN_PATH $ENV{TOOLCHAIN} CACHE STRING " " FORCE)
set(CROSS_COMPILE ${CMAKE_TOOLCHAIN_PATH}$ENV{CROSS_COMPILE_NAME} CACHE PATH "" FORCE)

set(CMAKE_INSTALL_PATH "${CMAKE_BINARY_DIR}deploy" CACHE PATH "" FORCE)

if(CMAKE_HOST_WIN32)
set(CMAKE_C_COMPILER "${CROSS_COMPILE}gcc.exe" CACHE PATH "" FORCE)
set(CMAKE_ASM_COMPILER "${CROSS_COMPILE}gcc.exe" CACHE PATH "" FORCE)
set(CMAKE_CC_COMPILER "${CROSS_COMPILE}g++.exe" CACHE PATH "" FORCE)
set(CMAKE_CXX_COMPILER "${CROSS_COMPILE}g++.exe" CACHE PATH "" FORCE)
set(CMAKE_CPP_COMPILER "${CROSS_COMPILE}cpp.exe" CACHE PATH "" FORCE)
set(CMAKE_LINKER "${CROSS_COMPILE}ld.exe" CACHE PATH "" FORCE)
set(CMAKE_STRIP "${CROSS_COMPILE}strip.exe" CACHE PATH "" FORCE)
set(CMAKE_OBJCOPY "${CROSS_COMPILE}objcopy.exe" CACHE PATH "" FORCE)
set(CMAKE_OBJDUMP "${CROSS_COMPILE}objdump.exe" CACHE PATH "" FORCE)
set(CMAKE_READELF "${CROSS_COMPILE}readelf.exe" CACHE PATH "" FORCE)
set(CMAKE_SIZE "${CROSS_COMPILE}size.exe" CACHE PATH "" FORCE)
set(CMAKE_NM "${CROSS_COMPILE}nm.exe" CACHE PATH "" FORCE)
set(CMAKE_AR "${CROSS_COMPILE}ar.exe" CACHE PATH "" FORCE)
else()
set(CMAKE_C_COMPILER "${CROSS_COMPILE}gcc" CACHE PATH "" FORCE)
set(CMAKE_ASM_COMPILER "${CROSS_COMPILE}gcc" CACHE PATH "" FORCE)
set(CMAKE_CC_COMPILER "${CROSS_COMPILE}g++" CACHE PATH "" FORCE)
set(CMAKE_CXX_COMPILER "${CROSS_COMPILE}g++" CACHE PATH "" FORCE)
set(CMAKE_CPP_COMPILER "${CROSS_COMPILE}cpp" CACHE PATH "" FORCE)
set(CMAKE_LINKER "${CROSS_COMPILE}ld"  CACHE PATH "" FORCE)
set(CMAKE_GOLD "${CROSS_COMPILE}gold"  CACHE PATH "" FORCE)
set(CMAKE_STRIP "${CROSS_COMPILE}strip" CACHE PATH "" FORCE)
set(CMAKE_OBJCOPY "${CROSS_COMPILE}objcopy" CACHE PATH "" FORCE)
set(CMAKE_OBJDUMP "${CROSS_COMPILE}objdump" CACHE PATH "" FORCE)
set(CMAKE_READELF "${CROSS_COMPILE}readelf" CACHE PATH "" FORCE)
set(CMAKE_SIZE "${CROSS_COMPILE}size" CACHE PATH "" FORCE)
set(CMAKE_NM "${CROSS_COMPILE}nm" CACHE PATH "" FORCE)
set(CMAKE_AR "${CROSS_COMPILE}ar" CACHE PATH "" FORCE)
endif()

set(PROJECT_BINARY_DIR ${CMAKE_SOURCE_DIR}/build)
include(mkrtos_cmake/top.cmake)
if (${CONFIG_ARCH} STREQUAL "cortex-m3" OR
    ${CONFIG_ARCH} STREQUAL "cortex-m4" OR
    ${CONFIG_ARCH} STREQUAL "cortex-m33" OR
    ${CONFIG_ARCH} STREQUAL "cortex-m7"
    )
    include(armv7_8.cmake)
endif()

#
# GCC 库路径自动检测（必须在 Kconfig 和 armv7_8.cmake 之后，
# 因为需要 CONFIG_ARCH / CONFIG_FLOAT_TYPE 可用）
#
# 根据 -mcpu / -mfloat-abi 自动推导正确的 multilib 目录。
# 若设置了 TOOLCHAIN_LIB 环境变量，对比自动检测值并警告不匹配。
#
string(REPLACE "\"" "" _arch ${CONFIG_ARCH})
string(REPLACE "\"" "" _float_type ${CONFIG_FLOAT_TYPE})

set(_gcc "${CROSS_COMPILE}gcc")
#
# -print-file-name= 返回 GCC 内部库的完整路径，
# 已包含版本号和 multilib 目录，无需额外拼接。
#
execute_process(
    COMMAND ${_gcc} -mcpu=${_arch} -mthumb
            -mfloat-abi=${_float_type} -print-file-name=
    OUTPUT_VARIABLE _auto_lib_path
    OUTPUT_STRIP_TRAILING_WHITESPACE
)

if (NOT "$ENV{TOOLCHAIN_LIB}" STREQUAL "")
    if (NOT "$ENV{TOOLCHAIN_LIB}" STREQUAL "${_auto_lib_path}")
        message(WARNING "TOOLCHAIN_LIB mismatch!")
        message(WARNING "  env:   $ENV{TOOLCHAIN_LIB}")
        message(WARNING "  auto:  ${_auto_lib_path}")
        message(WARNING "  Using auto-detected path (correct for ${_arch}/${_float_type})")
    endif()
endif()

execute_process(
    COMMAND ${_gcc} -mcpu=${_arch} -mthumb
            -mfloat-abi=${_float_type} -print-file-name=include
    OUTPUT_VARIABLE _auto_include_path
    OUTPUT_STRIP_TRAILING_WHITESPACE
)


set(GCC_LIB_PATH "${_auto_lib_path}")
set(GCC_INCLUDE_PATH "${_auto_include_path}")
message(STATUS "GCC_LIB_PATH: ${GCC_LIB_PATH}")
message(STATUS "GCC_INCLUDE_PATH: ${GCC_INCLUDE_PATH}")

set(CMAKE_C_LINK_EXECUTABLE "${CMAKE_LINKER} <OBJECTS> <CMAKE_C_LINK_FLAGS> <LINK_FLAGS> --start-group <LINK_LIBRARIES> --end-group -o <TARGET>" CACHE INTERNAL " " FORCE)
set(CMAKE_CXX_LINK_EXECUTABLE "${CMAKE_LINKER} <OBJECTS> <CMAKE_C_LINK_FLAGS> <LINK_FLAGS> --start-group <LINK_LIBRARIES> --end-group -o <TARGET>" CACHE INTERNAL " " FORCE)
