find_package(nlohmann_json CONFIG REQUIRED)

gp_add_test(
    NAME services_updater
    SOURCES
        client_test.cpp
        updater_test.cpp
    DEPS
        gp::contracts_settings
        gp::build_version
        gp::services_updater
        nlohmann_json::nlohmann_json
)

gp_add_test(
    NAME services_updater_integration
    SOURCES
        download_integration_test.cpp
    DEPS
        gp::services_updater
        gp::build_version
        nlohmann_json::nlohmann_json
    LABELS
        integration
)
