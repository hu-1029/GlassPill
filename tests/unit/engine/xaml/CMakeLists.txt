gp_add_test(
    NAME engine_xaml
    SOURCES
        element_mirror_test.cpp
        xaml_host_test.cpp
    DEPS
        gp::engine_xaml
        gp::engine_runtime
        ole32
)

target_include_directories(gp_test_engine_xaml PRIVATE "${PROJECT_SOURCE_DIR}/src/engine/xaml/src")
