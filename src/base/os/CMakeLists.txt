# base/os：系统版本、注册表、进程、模块与路径基础封装静态库

if(NOT TARGET WIL::WIL)
    find_package(wil CONFIG REQUIRED)
endif()

gp_add_library(
    NAME base_os
    SOURCES
        src/file_version.cpp
        src/module.cpp
        src/os_info.cpp
        src/paths.cpp
        src/process.cpp
        src/registry.cpp
    PUBLIC_DEPS
        gp::base_core
        WIL::WIL
    PRIVATE_DEPS
        advapi32
        ole32
        shell32
        user32
        version
)
