gp_add_library(
    NAME engine_safety
    SOURCES
        src/crash_guard.cpp
        src/exception_recorder.cpp
        src/guarded_call.cpp
        src/safe_mode.cpp
    PUBLIC_DEPS
        gp::base_config
        gp::base_os
        gp::contracts_ipc
    PRIVATE_DEPS
        gp::base_log
        gp::contracts_ids
        gp::contracts_settings
        user32
        psapi
)
