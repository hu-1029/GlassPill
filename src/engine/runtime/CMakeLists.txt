gp_add_library(
    NAME engine_runtime
    SOURCES
        src/feature_context.cpp
        src/feature_manager.cpp
        src/service_registry.cpp
    PUBLIC_DEPS
        gp::base_config
        gp::base_core
        gp::base_log
        gp::base_os
        gp::contracts_ipc
    PRIVATE_DEPS
        gp::contracts_settings
        gp::engine_safety
)
