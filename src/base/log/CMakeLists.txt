# base/log：高性能异步滚动文件日志与内存环形缓冲静态库

if(NOT TARGET WIL::WIL)
    find_package(wil CONFIG REQUIRED)
endif()

gp_add_library(
    NAME base_log
    SOURCES
        src/log.cpp
    PUBLIC_DEPS
        gp::base_core
    PRIVATE_DEPS
        gp::base_os
        WIL::WIL
)
