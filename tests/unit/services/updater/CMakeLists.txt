find_package(nlohmann_json CONFIG REQUIRED)

gp_add_test(
    NAME services_updater
    SOURCES
        updater_test.cpp
    DEPS
        gp::services_updater
        nlohmann_json::nlohmann_json
)

gp_add_test(
    NAME services_updater_integration
    SOURCES
        download_integration_test.cpp
    DEPS
        gp::services_updater
    LABELS
        integration
)
