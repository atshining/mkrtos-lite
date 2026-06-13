cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} \
    -Werror \
    -Wno-unused-parameter \
    -Wno-unused-function \
    -Wno-unused-variable \
    -Wno-deprecated \
    -Wno-unused-but-set-variable \
    -Os \
")

include_directories(${CMAKE_SOURCE_DIR}/)
include_directories(${CMAKE_SOURCE_DIR}/mkrtos_boot/inc)

file(GLOB deps *.c lib/*.c)

if(${CONFIG_CPU_TYPE} STREQUAL "stm32f205rft6")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DUSE_STDPERIPH_DRIVER")
    file(GLOB bsp_src ${CMAKE_SOURCE_DIR}/mkrtos_bsp/STM32/STM32F2xx_StdPeriph_Lib_V1.1.0/Libraries/STM32F2xx_StdPeriph_Driver/src/*.c)
    list(APPEND deps ${bsp_src})
    include_directories(
        ${CMAKE_SOURCE_DIR}/mkrtos_boot/bsp/${CONFIG_CPU_TYPE}

        ${CMAKE_SOURCE_DIR}/mkrtos_bsp/STM32/STM32F2xx_StdPeriph_Lib_V1.1.0/Libraries/STM32F2xx_StdPeriph_Driver/inc
        ${CMAKE_SOURCE_DIR}/mkrtos_bsp/STM32/STM32F2xx_StdPeriph_Lib_V1.1.0/Libraries/CMSIS/Include
        ${CMAKE_SOURCE_DIR}/mkrtos_bsp/STM32/STM32F2xx_StdPeriph_Lib_V1.1.0/Libraries/CMSIS/Device/ST/STM32F2xx/Include
    )
    add_subdirectory(bsp/${CONFIG_CPU_TYPE})
    set(LINKS_FLAGS " --gc-section ")
endif()

add_executable(bootstrap.elf ${deps})

set_target_properties(bootstrap.elf PROPERTIES LINK_FLAGS "-T ${CMAKE_CURRENT_LIST_DIR}/bsp/${CONFIG_CPU_TYPE}/link.lds ${LINKS_FLAGS} ")

add_custom_target(
    boot_link_file_dump ALL
    COMMAND
    ${CMAKE_C_COMPILER}
    -include ${CMAKE_SOURCE_DIR}/build/autoconf.h
    -E -P -<${CMAKE_CURRENT_LIST_DIR}/bsp/${CONFIG_CPU_TYPE}/link.lds.S>
    ${CMAKE_CURRENT_LIST_DIR}/bsp/${CONFIG_CPU_TYPE}/link.lds
)

target_link_libraries(
    bootstrap.elf
    --whole-archive
    boot_bsp
    --no-whole-archive
    ${GCC_LIB_PATH}/libgcc.a
)

file(MAKE_DIRECTORY ${CMAKE_SOURCE_DIR}/build/output)

file(MAKE_DIRECTORY ${CMAKE_SOURCE_DIR}/build/output/cpio)

add_custom_target(
    bootstrap_dump ALL
    COMMAND
    ${CMAKE_OBJCOPY} -O binary -S bootstrap.elf bootstrap.bin
    COMMAND
    ${CMAKE_COMMAND} -E copy bootstrap.bin ${CMAKE_SOURCE_DIR}/build/output/bootstrap
    COMMAND
    ${CMAKE_COMMAND} -E copy bootstrap.elf ${CMAKE_SOURCE_DIR}/build/output/bootstrap.elf
    COMMAND
    ${CMAKE_SIZE} bootstrap.elf
)

# execute_process( COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/build/include)
add_dependencies(bootstrap_dump bootstrap.elf)
add_dependencies(bootstrap.elf boot_bsp)
add_dependencies(bootstrap.elf boot_link_file_dump)

# install: 将 elf 和 bin 安装到 mkrtos_img/bin 目录
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/bootstrap.bin PROPERTIES GENERATED TRUE)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/bootstrap.bin
    ${CMAKE_CURRENT_BINARY_DIR}/bootstrap.elf
  DESTINATION ${CMAKE_SOURCE_DIR}/mkrtos_img/bin
)