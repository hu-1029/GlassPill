gp_add_test(
    NAME services_catalog
    SOURCES catalog_test.cpp
    DEPS gp::services_catalog
)

gp_add_test(
    NAME services_catalog_native
    SOURCES native_test.cpp
    DEPS gp::services_catalog gp::base_os ole32 user32
    LABELS integration
)
