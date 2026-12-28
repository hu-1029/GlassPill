find_package(cppwinrt CONFIG REQUIRED)

find_package(nlohmann_json CONFIG REQUIRED)

gp_add_shared_library(
    NAME loader
    OUTPUT_NAME GlassLoader
    DEF_FILE src/loader.def
    VERSION_DESCRIPTION "GlassPill Loader"
    SOURCES
        src/bootstrap.cpp
        src/diagnostics.cpp
        src/class_factory.cpp
        src/dll_main.cpp
        src/feature_list.cpp
        src/gate.cpp
        src/services_setup.cpp
        src/shell_service_object.cpp
    DEPS
        nlohmann_json::nlohmann_json
        gp::base_core
        gp::base_os
        gp::contracts_ids
        gp::contracts_settings
        gp::engine_hook
        gp::engine_runtime
        gp::engine_safety
        gp::engine_shell
        gp::engine_symbols
        gp::engine_xaml
        gp::feature_taskbar_transparency
        gp::services_registration
        Microsoft::CppWinRT
        shell32
        user32
        uuid
)
set_property(TARGET gp_loader PROPERTY GP_INLINE_HOOKS ON)
