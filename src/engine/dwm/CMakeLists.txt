# engine/dwm：DWM 公开与未公开窗口特效属性的类型安全封装静态库

gp_add_library(
    NAME engine_dwm
    SOURCES
        src/accent.cpp
        src/dwm_attributes.cpp
    PUBLIC_DEPS
        gp::base_core
        gp::base_config
        gp::contracts_settings
    PRIVATE_DEPS
        user32
        dwmapi
)
