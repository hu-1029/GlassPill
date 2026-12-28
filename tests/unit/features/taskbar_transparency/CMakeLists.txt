find_package(nlohmann_json CONFIG REQUIRED)

gp_add_test(
    NAME feature_taskbar_transparency
    SOURCES
        accent_controller_test.cpp
        feature_test.cpp
        real_rules_test.cpp
        lifecycle_degradation_test.cpp
        settings_model_test.cpp
        state_machine_test.cpp
        transition_coordinator_test.cpp
        xaml_background_test.cpp
    DEPS
        gp::feature_taskbar_transparency
        gp::base_config
        gp::base_core
        gp::base_os
        gp::contracts_ipc
        gp::contracts_settings
        gp::engine_dwm
        gp::engine_hook
        gp::engine_runtime
        gp::engine_shell
        gp::engine_xaml
        nlohmann_json::nlohmann_json
        dwmapi
        gdi32
        user32
)
set_property(TARGET gp_test_feature_taskbar_transparency PROPERTY GP_INLINE_HOOKS ON)

set_property(SOURCE xaml_background_test.cpp APPEND PROPERTY INCLUDE_DIRECTORIES
    "${PROJECT_SOURCE_DIR}/tests/unit/engine/xaml"
    "${PROJECT_SOURCE_DIR}/src/engine/xaml/src"
)

target_include_directories(gp_test_feature_taskbar_transparency PRIVATE
    "${PROJECT_SOURCE_DIR}/src/features/taskbar_transparency"
    "${PROJECT_SOURCE_DIR}/src/features/taskbar_transparency/src"
)

file(RELATIVE_PATH _fixtures "${CMAKE_CURRENT_BINARY_DIR}" "${PROJECT_SOURCE_DIR}/tests/fixtures/xaml")
target_compile_definitions(gp_test_feature_taskbar_transparency PRIVATE
    GP_REAL_XAML_FIXTURES="${_fixtures}")
