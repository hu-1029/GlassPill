gp_add_test(
    NAME engine_runtime
    SOURCES
        feature_manager_test.cpp
        service_registry_test.cpp
    DEPS
        gp::contracts_settings
        gp::engine_runtime
        gp::engine_safety
)
