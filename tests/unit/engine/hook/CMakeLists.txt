gp_add_test(
    NAME engine_hook
    SOURCES
        hook_registry_test.cpp
    DEPS
        gp::engine_hook
        gp::engine_runtime
        gp::base_log
        gp::base_os
        ole32
)
