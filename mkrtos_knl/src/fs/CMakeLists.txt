cmake_minimum_required(VERSION 3.13)

file(GLOB deps
    *.c
    *.S
)

add_library(fs STATIC ${deps})
target_include_directories(fs
    PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/
)

# LittleFS 支持 — 仅在 Kconfig 中启用时编译
if(${CONFIG_VFS_LITTLEFS})
    file(GLOB littlefs_deps
        littlefs/lfs.c
        littlefs/lfs_util.c
        littlefs/bd/lfs_rambd.c
    )
    target_sources(fs PRIVATE ${littlefs_deps})
    target_include_directories(fs PUBLIC
        ${CMAKE_CURRENT_LIST_DIR}/littlefs/
        ${CMAKE_CURRENT_LIST_DIR}/littlefs/bd/
    )
    target_compile_definitions(fs PRIVATE LFS_DEFINES=littlefs_port.h)
endif()

# appfs 支持 — 仅在 Kconfig 中启用时编译
if(${CONFIG_VFS_APPFS})
    target_sources(fs PRIVATE appfs/appfs.c)
    target_include_directories(fs PUBLIC ${CMAKE_CURRENT_LIST_DIR}/appfs/)
endif()
