gp_add_test(
    NAME services_profile
    SOURCES
        change_journal_test.cpp
    DEPS
        gp::services_profile
        gp::contracts_ipc
        gp::base_os
        ole32
)
