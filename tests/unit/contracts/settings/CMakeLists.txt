# contracts/settings 单元测试

gp_add_test(
    NAME contracts_settings
    SOURCES
        settings_test.cpp
    DEPS
        gp::contracts_settings
        gp::base_log
)
