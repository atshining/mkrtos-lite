cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ")
file(GLOB deps *.c)

add_executable(spawn_child.elf ${deps} ${START_SRC})
target_link_libraries(spawn_child.elf PUBLIC c ${GCC_LIB_PATH}/libgcc.a)
target_link_directories(spawn_child.elf PUBLIC ${GCC_LIB_PATH})
target_include_directories(spawn_child.elf PUBLIC)

add_dependencies(spawn_child.elf c)

set_target_properties(spawn_child.elf PROPERTIES LINK_FLAGS
    "-T ${CMAKE_CURRENT_LIST_DIR}/../../link.lds -pie --gc-section -no-dynamic-linker")

add_custom_target(spawn_child_dump ALL
    COMMAND ${CMAKE_OBJCOPY} -O binary -S spawn_child.elf spawn_child.bin
    COMMAND ${CMAKE_COMMAND} -E copy spawn_child.bin ${CMAKE_SOURCE_DIR}/build/output/spawn_child
    COMMAND ${CMAKE_COMMAND} -E copy spawn_child.elf ${CMAKE_SOURCE_DIR}/build/output/spawn_child.elf
    COMMAND ${CMAKE_SIZE} spawn_child.elf)

add_dependencies(spawn_child_dump spawn_child.elf)

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/spawn_child.bin
    DESTINATION ${CMAKE_SOURCE_DIR}/mkrtos_img/app)
