cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS}  -Os ")
file(GLOB deps *.c)

add_executable(benchmark.elf ${deps} ${START_SRC})
target_link_libraries(benchmark.elf PUBLIC c ${GCC_LIB_PATH}/libgcc.a)
target_link_directories(benchmark.elf PUBLIC ${GCC_LIB_PATH})
target_include_directories(benchmark.elf PUBLIC)

add_dependencies(benchmark.elf c)

set_target_properties(benchmark.elf PROPERTIES LINK_FLAGS
    "-T ${CMAKE_CURRENT_LIST_DIR}/../../link.lds -pie --gc-section -no-dynamic-linker")

add_custom_target(benchmark_dump ALL
    COMMAND ${CMAKE_OBJCOPY} -O binary -S benchmark.elf benchmark.bin
    COMMAND ${CMAKE_COMMAND} -E copy benchmark.bin ${CMAKE_SOURCE_DIR}/build/output/benchmark
    COMMAND ${CMAKE_COMMAND} -E copy benchmark.elf ${CMAKE_SOURCE_DIR}/build/output/benchmark.elf
    COMMAND ${CMAKE_SIZE} benchmark.elf)

add_dependencies(benchmark_dump benchmark.elf)

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/benchmark.bin
    DESTINATION ${CMAKE_SOURCE_DIR}/mkrtos_img/app)
