find_package(nlohmann_json CONFIG REQUIRED)

gp_add_executable(
    NAME sym_probe
    OUTPUT_NAME sym_probe
    SOURCES main.cpp
    DEPS
        gp::base_core
        gp::base_os
        gp::base_pe
        gp::services_symbol_resolver
        nlohmann_json::nlohmann_json
    VERSION_DESCRIPTION "GlassPill 符号探测工具"
)
