# base/core 单元测试

gp_add_test(
    NAME base_core
    SOURCES
        error_test.cpp
        result_test.cpp
        strings_test.cpp
        utilities_test.cpp
    DEPS
        gp::base_core
)
