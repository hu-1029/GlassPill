gp_add_test(
    NAME engine_dwm
    SOURCES
        accent_test.cpp
        color_test.cpp
        effect_test.cpp
    DEPS
        gp::engine_dwm
        gp::base_core
        gp::base_config
        gp::contracts_settings
        user32
        dwmapi
)
