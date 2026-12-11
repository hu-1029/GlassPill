# base/log 单元测试

gp_add_test(
    NAME base_log
    SOURCES
        log_test.cpp
    DEPS
        gp::base_log
        gp::base_os
        ole32
)
