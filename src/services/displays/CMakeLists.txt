find_package(wil CONFIG REQUIRED)

gp_add_library(
    NAME services_displays
    SOURCES
        src/displays.cpp
        src/native.cpp
    PUBLIC_DEPS
        gp::contracts_ipc
        gp::contracts_settings
    PRIVATE_DEPS
        gp::base_os
        WIL::WIL
        setupapi advapi32 user32 shcore
)
