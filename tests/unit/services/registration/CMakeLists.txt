gp_add_test(
    NAME services_registration
    SOURCES
        registration_test.cpp
    DEPS
        gp::base_core
        gp::base_os
        gp::contracts_ids
        gp::services_registration
        gp::build_version
        ole32
)
