gp_add_test(
    NAME services_autostart
    SOURCES
        autostart_test.cpp
    DEPS
        gp::base_core
        gp::base_os
        gp::services_autostart
        ole32
        oleaut32
        taskschd
)
