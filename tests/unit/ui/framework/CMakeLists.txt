gp_add_test(
    NAME ui_framework
    SOURCES framework_test.cpp appearance_test.cpp controls_test.cpp advanced_test.cpp automation_test.cpp i18n_test.cpp visual_test.cpp
    DEPS gp::ui_framework gp::contracts_settings
)

gp_embed_i18n(gp_test_ui_framework)
