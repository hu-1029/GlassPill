gp_add_test(
    NAME services_symbol_resolver
    SOURCES
        symbol_resolver_test.cpp
    DEPS
        gp::base_core
        gp::base_ipc
        gp::base_os
        gp::base_pe
        gp::contracts_ids
        gp::services_symbol_resolver
        ole32
        ws2_32
)
add_dependencies(gp_test_services_symbol_resolver gp_symbol_target)

gp_add_test(
    NAME services_symbol_resolver_integration
    SOURCES
        symbol_resolver_integration_test.cpp
    DEPS
        gp::base_core
        gp::base_os
        gp::base_pe
        gp::services_symbol_resolver
        ole32
    LABELS
        integration
)
