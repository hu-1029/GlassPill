gp_add_library(
    NAME services_injector
    SOURCES
        src/injector.cpp
    PUBLIC_DEPS
        gp::base_core
        gp::contracts_ipc
    PRIVATE_DEPS
        gp::base_log
        gp::base_os
        gp::contracts_ids
        user32
)
