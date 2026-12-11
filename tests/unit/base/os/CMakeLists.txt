# base/os 单元测试

gp_add_test(
    NAME base_os
    SOURCES
        file_version_test.cpp
        os_info_test.cpp
        paths_test.cpp
        process_module_test.cpp
        registry_test.cpp
    DEPS
        gp::base_os
        ole32
)
