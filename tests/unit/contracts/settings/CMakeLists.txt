# contracts/settings 单元测试

gp_add_test(
    NAME contracts_settings
    SOURCES
        settings_test.cpp
        profile_test.cpp
        theme_manifest_test.cpp
        visual_spec_test.cpp
    DEPS
        gp::contracts_settings
        gp::contracts_ipc
        gp::base_log
        advapi32
        ole32
)
