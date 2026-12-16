set(_loader_src "${PROJECT_SOURCE_DIR}/src/apps/loader/src")

gp_add_test(
    NAME apps_loader
    SOURCES
        gate_test.cpp
        loader_test.cpp
        services_setup_test.cpp
        "${_loader_src}/feature_list.cpp"
        "${_loader_src}/gate.cpp"
        "${_loader_src}/services_setup.cpp"
    DEPS
        gp::base_core
        gp::base_os
        gp::contracts_ids
        gp::contracts_settings
        gp::engine_hook
        gp::engine_runtime
        gp::engine_shell
        gp::engine_symbols
        gp::engine_xaml
        gp::feature_taskbar_transparency
        gp::services_registration
        advapi32
        ole32
        shell32
        user32
        uuid
)

target_include_directories(gp_test_apps_loader PRIVATE "${_loader_src}")
add_dependencies(gp_test_apps_loader gp_loader)
