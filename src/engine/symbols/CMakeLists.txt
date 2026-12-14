gp_add_library(
    NAME engine_symbols
    SOURCES
        src/dll_notification.cpp
        src/pattern_matcher.cpp
        src/symbol_resolver.cpp
    PUBLIC_DEPS
        gp::base_core
        gp::contracts_ipc
        gp::engine_runtime
    PRIVATE_DEPS
        gp::base_ipc
        gp::base_log
        gp::base_os
        gp::base_pe
        gp::contracts_ids
        gp::engine_safety
)
