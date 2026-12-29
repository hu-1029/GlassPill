find_package(wil CONFIG REQUIRED)

gp_add_library(
    NAME services_catalog
    SOURCES
        src/catalog.cpp
        src/shell_source.cpp
    PUBLIC_DEPS
        gp::contracts_ipc
        gp::contracts_settings
        gp::base_core
    PRIVATE_DEPS
        gp::base_os
        WIL::WIL
        shell32 ole32 uuid gdi32 user32
)
