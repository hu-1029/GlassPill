add_subdirectory(safety)
add_subdirectory(runtime)
add_subdirectory(hook)
add_subdirectory(symbols)
add_subdirectory(dwm)
add_subdirectory(shell)
add_subdirectory(xaml)

gp_add_test(
    NAME engine_hook_chain
    SOURCES hook_chain_test.cpp
    DEPS
        gp_hook_target
        gp::base_core
        gp::base_ipc
        gp::base_os
        gp::base_pe
        gp::contracts_ids
        gp::contracts_ipc
        gp::engine_hook
        gp::engine_runtime
        gp::engine_symbols
        gp::services_symbol_resolver
        ole32
    LABELS unit
)
set_property(TARGET gp_test_engine_hook_chain PROPERTY GP_INLINE_HOOKS ON)
