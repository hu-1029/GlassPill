find_package(nlohmann_json CONFIG REQUIRED)
find_package(wil CONFIG REQUIRED)

gp_add_library(
    NAME services_profile
    SOURCES
        src/change_journal.cpp
    PUBLIC_DEPS
        gp::contracts_settings
        gp::base_config
    PRIVATE_DEPS
        gp::contracts_ids
        gp::contracts_ipc
        gp::base_os
        nlohmann_json::nlohmann_json
        WIL::WIL
)
