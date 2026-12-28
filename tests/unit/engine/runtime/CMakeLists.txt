find_package(nlohmann_json CONFIG REQUIRED)

gp_add_test(
    NAME engine_runtime
    SOURCES
        coalescer_test.cpp
        engine_thread_test.cpp
        feature_manager_test.cpp
        runtime_test.cpp
        service_registry_test.cpp
    DEPS
        nlohmann_json::nlohmann_json
        gp::base_ipc
        gp::build_version
        gp::contracts_ids
        gp::contracts_settings
        gp::engine_runtime
        gp::engine_safety
        advapi32
        ole32
)
