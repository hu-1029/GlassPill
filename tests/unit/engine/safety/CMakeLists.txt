gp_add_test(
    NAME engine_safety
    SOURCES
        crash_guard_test.cpp
        exception_test.cpp
        safe_mode_test.cpp
    DEPS
        gp::engine_safety
        gp::contracts_settings
        gp::base_log
        ole32
        advapi32
)
