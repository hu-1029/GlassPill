find_package(cppwinrt CONFIG REQUIRED)

gp_add_library(
    NAME ui_framework
    SOURCES
        src/app_window.cpp
        src/automation.cpp
        src/color_model.cpp
        src/color_picker.cpp
        src/effect_preview.cpp
        src/range_control.cpp
        src/combo_box.cpp
        src/controls.cpp
        src/element.cpp
        src/groups.cpp
        src/i18n.cpp
        src/renderer.cpp
        src/text_layout.cpp
        src/theme.cpp
    PUBLIC_DEPS
        gp::base_core
        gp::base_config
        gp::base_i18n
    PRIVATE_DEPS
        gp::base_os
        Microsoft::CppWinRT
        d2d1
        d3d11
        dcomp
        dwmapi
        dwrite
        dxgi
        uiautomationcore
        oleaut32
        user32
        windowsapp
)
