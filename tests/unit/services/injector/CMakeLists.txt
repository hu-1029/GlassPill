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

gp_add_version_resource(gp_test_services_injector
    DESCRIPTION "GlassPill Injector Tests"
    ORIGINAL_FILENAME "gp_test_services_injector.exe"
)
