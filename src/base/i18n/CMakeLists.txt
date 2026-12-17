# base/i18n：多语言 JSON 解析、RCDATA 嵌入资源读取、系统语言推导与缺失键回退静态库

find_package(nlohmann_json CONFIG REQUIRED)

gp_add_library(
    NAME base_i18n
    SOURCES
        src/i18n.cpp
    PUBLIC_DEPS
        gp::base_core
    PRIVATE_DEPS
        gp::base_log
        nlohmann_json::nlohmann_json
)
