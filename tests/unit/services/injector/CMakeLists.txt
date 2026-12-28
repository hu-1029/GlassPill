gp_add_test(
    NAME services_injector
    SOURCES
        injector_test.cpp
    DEPS
        gp::base_core
        gp::base_os
        gp::contracts_ipc
        gp::services_injector
        ole32
)
