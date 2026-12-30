# contracts/ipc 单元测试

gp_add_test(
    NAME contracts_ipc
    SOURCES
        activity_test.cpp
        ipc_test.cpp
        catalog_test.cpp
        display_snapshot_test.cpp
        profile_protocol_test.cpp
    DEPS
        gp::contracts_ipc
)
