cmake_minimum_required(VERSION 3.13)

if (${CONFIG_ARCH_STRIP} STREQUAL "cortex-m")
    add_subdirectory(cortex-m)
endif()

