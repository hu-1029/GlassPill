# base/config 单元测试

gp_add_test(
    NAME base_config
    SOURCES
        config_store_test.cpp
        migration_test.cpp
        package_test.cpp
        private_file_test.cpp
        watcher_test.cpp
    DEPS
        gp::base_config
        gp::base_os
        ole32
)
