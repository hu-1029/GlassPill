gp_add_test(
    NAME engine_runtime
    SOURCES
        coalescer_test.cpp
        engine_thread_test.cpp
        feature_manager_test.cpp
        service_registry_test.cpp
    DEPS
        gp::contracts_settings
        gp::engine_runtime
        gp::engine_safety
)
