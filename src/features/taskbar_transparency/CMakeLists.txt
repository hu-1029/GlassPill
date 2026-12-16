# features/taskbar_transparency：透明与椭圆胶囊任务栏功能模块

gp_add_library(
    NAME feature_taskbar_transparency
    SOURCES
        src/accent_controller.cpp
        src/feature.cpp
        src/settings_model.cpp
        src/state_machine.cpp
        src/transition_coordinator.cpp
        src/xaml_background.cpp
    PUBLIC_DEPS
        gp::engine_runtime
    PRIVATE_DEPS
        gp::base_config
        gp::base_core
        gp::base_log
        gp::contracts_ipc
        gp::contracts_settings
        gp::engine_dwm
        gp::engine_hook
        gp::engine_shell
        gp::engine_xaml
        dwmapi
        gdi32
        user32
)

target_include_directories(gp_feature_taskbar_transparency PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
