gp_add_test(
    NAME services_displays
    SOURCES displays_test.cpp
    DEPS gp::services_displays
)
target_include_directories(gp_test_services_displays PRIVATE "${PROJECT_SOURCE_DIR}/src/services/displays/src")

gp_add_test(
    NAME services_displays_native
    SOURCES native_test.cpp
    DEPS gp::services_displays gp::engine_shell gp::base_os user32
    LABELS integration
)
