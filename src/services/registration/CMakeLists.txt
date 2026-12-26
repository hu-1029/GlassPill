gp_add_library(
    NAME services_registration
    SOURCES
        src/lifecycle.cpp
        src/restart_shell.cpp
        src/registration.cpp
    PUBLIC_DEPS
        gp::base_core
    PRIVATE_DEPS
        gp::base_log
        gp::base_os
        gp::contracts_ids
        advapi32
        rstrtmgr
        user32
)
