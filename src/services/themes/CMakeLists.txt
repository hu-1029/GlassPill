find_package(wil CONFIG REQUIRED)

gp_add_library(
    NAME services_themes
    SOURCES
        src/local_package.cpp
    PUBLIC_DEPS
        gp::contracts_settings
        gp::base_config
    PRIVATE_DEPS
        WIL::WIL
)
