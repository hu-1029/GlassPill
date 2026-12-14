gp_add_test(
    NAME engine_hook
    SOURCES
        hook_registry_test.cpp
        pointer_hook_test.cpp
    DEPS
        gp::engine_hook
        gp_iat_target
        gp::engine_runtime
        gp::base_log
        gp::base_os
        ole32
)
