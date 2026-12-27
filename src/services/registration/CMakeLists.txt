gp_add_library(
    NAME services_registration
    SOURCES
        src/lifecycle.cpp
        src/registration.cpp
    PUBLIC_DEPS
        gp::base_core
    PRIVATE_DEPS
        gp::base_log
        gp::base_os
        gp::contracts_ids
        gp::build_version
        advapi32
        user32
)
