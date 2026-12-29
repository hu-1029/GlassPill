# base/config：类型化设置存储引擎、变更异步订阅与版本迁移静态库

if(NOT TARGET WIL::WIL)
    find_package(wil CONFIG REQUIRED)
endif()

gp_add_library(
    NAME base_config
    SOURCES
        src/backend.cpp
        src/config_store.cpp
        src/migration.cpp
        src/package.cpp
        src/private_file.cpp
        src/watcher.cpp
    PUBLIC_DEPS
        gp::base_core
        gp::base_log
    PRIVATE_DEPS
        gp::base_os
        WIL::WIL
        advapi32
        bcrypt
        crypt32
)
