gp_add_test(
    NAME engine_shell
    SOURCES
        monitor_test.cpp
        shell_aggregator_test.cpp
        shell_state_test.cpp
        shell_surfaces_test.cpp
        taskbar_locator_test.cpp
    DEPS
        gp::engine_shell
        gp::engine_runtime
        gp::base_core
        user32
)

target_include_directories(gp_test_engine_shell PRIVATE "${PROJECT_SOURCE_DIR}/src/engine/shell/src")
