find_package(nlohmann_json CONFIG REQUIRED)

gp_add_test(
    NAME engine_xaml
    SOURCES
        animation_test.cpp
        early_attach_test.cpp
        real_baseline_test.cpp
        element_mirror_test.cpp
        rule_engine_test.cpp
        selector_test.cpp
        tree_relay_test.cpp
        xaml_host_test.cpp
    DEPS
        gp::engine_xaml
        gp::engine_hook
        windowsapp
        gp::engine_runtime
        nlohmann_json::nlohmann_json
        ole32
)

target_include_directories(gp_test_engine_xaml PRIVATE "${PROJECT_SOURCE_DIR}/src/engine/xaml/src")
file(RELATIVE_PATH _fixtures "${CMAKE_CURRENT_BINARY_DIR}" "${PROJECT_SOURCE_DIR}/tests/fixtures/xaml")
target_compile_definitions(gp_test_engine_xaml PRIVATE
    GP_TASKBAR_FIXTURE="${_fixtures}/taskbar_sample.json"
    GP_REAL_XAML_FIXTURES="${_fixtures}")
