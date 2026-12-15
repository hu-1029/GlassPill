set(_loader_src "${PROJECT_SOURCE_DIR}/src/apps/loader/src")

gp_add_test(
    NAME apps_loader
    SOURCES
        gate_test.cpp
        loader_test.cpp
        "${_loader_src}/gate.cpp"
    DEPS
        gp::base_os
        gp::contracts_ids
        gp::engine_runtime
        shell32
        user32
        uuid
)

target_include_directories(gp_test_apps_loader PRIVATE "${_loader_src}")
add_dependencies(gp_test_apps_loader gp_loader)
