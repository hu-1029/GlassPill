find_package(nlohmann_json CONFIG REQUIRED)

gp_add_library(
    NAME engine_runtime
    SOURCES
        src/coalescer.cpp
        src/diagnostics.cpp
        src/dll_notification.cpp
        src/engine_thread.cpp
        src/feature_context.cpp
        src/feature_manager.cpp
        src/runtime.cpp
        src/runtime_ipc.cpp
        src/service_registry.cpp
        src/startup_timing.cpp
        src/unload_scope.cpp
    PUBLIC_DEPS
        gp::base_config
        gp::base_core
        gp::base_log
        gp::base_os
        gp::contracts_ipc
    PRIVATE_DEPS
        nlohmann_json::nlohmann_json
        gp::base_ipc
        gp::build_version
        gp::contracts_ids
        gp::contracts_settings
        gp::engine_safety
        version
        ole32
        user32
)
