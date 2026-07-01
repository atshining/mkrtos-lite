cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ")
file(GLOB deps *.c)

add_executable(spawn_parent.elf ${deps} ${START_SRC})
target_link_libraries(spawn_parent.elf PUBLIC c ${GCC_LIB_PATH}/libgcc.a)
target_link_directories(spawn_parent.elf PUBLIC ${GCC_LIB_PATH})
target_include_directories(spawn_parent.elf PUBLIC)

add_dependencies(spawn_parent.elf c)

set_target_properties(spawn_parent.elf PROPERTIES LINK_FLAGS
    "-T ${CMAKE_CURRENT_LIST_DIR}/../../link.lds -pie --gc-section -no-dynamic-linker")

add_custom_target(spawn_parent_dump ALL
    COMMAND ${CMAKE_OBJCOPY} -O binary -S spawn_parent.elf spawn_parent.bin
    COMMAND ${CMAKE_COMMAND} -E copy spawn_parent.bin ${CMAKE_SOURCE_DIR}/build/output/spawn_parent
    COMMAND ${CMAKE_COMMAND} -E copy spawn_parent.elf ${CMAKE_SOURCE_DIR}/build/output/spawn_parent.elf
    COMMAND ${CMAKE_SIZE} spawn_parent.elf)

add_dependencies(spawn_parent_dump spawn_parent.elf)

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/spawn_parent.bin
    DESTINATION ${CMAKE_SOURCE_DIR}/mkrtos_img/app)
