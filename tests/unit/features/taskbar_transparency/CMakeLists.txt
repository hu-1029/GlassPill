gp_add_test(
    NAME feature_taskbar_transparency
    SOURCES
        feature_test.cpp
        settings_model_test.cpp
    DEPS
        gp::feature_taskbar_transparency
        gp::base_config
        gp::base_core
        gp::base_os
        gp::contracts_settings
        gp::engine_dwm
        gp::engine_runtime
        gp::engine_xaml
)

target_include_directories(gp_test_feature_taskbar_transparency PRIVATE
    "${PROJECT_SOURCE_DIR}/src/features/taskbar_transparency"
    "${PROJECT_SOURCE_DIR}/src/features/taskbar_transparency/src"
)
