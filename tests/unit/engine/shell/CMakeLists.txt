gp_add_test(
    NAME engine_shell
    SOURCES
        monitor_test.cpp
        shell_surfaces_test.cpp
        taskbar_locator_test.cpp
    DEPS
        gp::engine_shell
        gp::base_core
        user32
)
