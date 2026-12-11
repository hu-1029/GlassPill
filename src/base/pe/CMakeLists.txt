# base/pe：PE 映像解析、模块唯一身份、特征码扫描、最小指令解码与符号缓存/请求文件编解码静态库

if(NOT TARGET WIL::WIL)
    find_package(wil CONFIG REQUIRED)
endif()

gp_add_library(
    NAME base_pe
    SOURCES
        src/file_io.cpp
        src/module_identity.cpp
        src/pattern.cpp
        src/pe_image.cpp
        src/symbol_cache.cpp
        src/symbol_request.cpp
    PUBLIC_DEPS
        gp::base_core
        WIL::WIL
    PRIVATE_DEPS
        gp::base_log
        gp::base_os
        advapi32
)
