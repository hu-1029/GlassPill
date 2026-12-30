gp_add_test(
    NAME services_activity
    SOURCES activity_test.cpp
    DEPS gp::services_activity
)

gp_add_test(
    NAME services_activity_native
    SOURCES native_test.cpp
    DEPS gp::services_activity gp::services_displays gp::base_os user32
    LABELS integration
)
