gp_add_test(
    NAME engine_symbols
    SOURCES
        symbol_resolver_test.cpp
    DEPS
        gp::base_core
        gp::base_ipc
        gp::base_os
        gp::base_pe
        gp::contracts_ids
        gp::contracts_ipc
        gp::engine_runtime
        gp::engine_symbols
        ole32
)
add_dependencies(gp_test_engine_symbols gp_symbol_target)
