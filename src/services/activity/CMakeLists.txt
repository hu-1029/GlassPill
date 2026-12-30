gp_add_library(
    NAME services_activity
    SOURCES
        src/activity.cpp
        src/native.cpp
    PUBLIC_DEPS
        gp::contracts_ipc
        gp::contracts_settings
    PRIVATE_DEPS
        gp::base_os
        user32 dwmapi shell32 wtsapi32 uuid
)
