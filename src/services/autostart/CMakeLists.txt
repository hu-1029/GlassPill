gp_add_library(
    NAME services_autostart
    SOURCES
        src/autostart.cpp
    PUBLIC_DEPS
        gp::base_core
    PRIVATE_DEPS
        gp::base_log
        gp::base_os
        advapi32
        ole32
        oleaut32
        taskschd
)
