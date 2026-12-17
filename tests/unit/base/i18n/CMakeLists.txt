gp_add_test(
    NAME base_i18n
    SOURCES
        i18n_test.cpp
    DEPS
        gp::base_i18n
        gp::base_log
)

gp_embed_i18n(gp_test_base_i18n)
