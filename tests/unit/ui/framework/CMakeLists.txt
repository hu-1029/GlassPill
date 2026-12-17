gp_add_test(
    NAME ui_framework
    SOURCES framework_test.cpp controls_test.cpp advanced_test.cpp automation_test.cpp
    DEPS gp::ui_framework
)
