# base/pe 单元测试

gp_add_test(
    NAME base_pe
    SOURCES
        module_identity_test.cpp
        pattern_test.cpp
        pe_image_test.cpp
        symbol_cache_request_test.cpp
    DEPS
        gp::base_os
        gp::base_pe
        ole32
)
