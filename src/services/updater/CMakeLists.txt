find_package(nlohmann_json CONFIG REQUIRED)

set(GP_UPDATE_PUBLISHER "$ENV{GP_UPDATE_PUBLISHER}" CACHE STRING "更新包签名证书使用者 CN，留空时仍须验证独立更新签名")

gp_add_library(
    NAME services_updater
    SOURCES
        src/client.cpp
        src/manifest.cpp
        src/release.cpp
        src/https.cpp
        src/updater.cpp
        src/verifier.cpp
    PUBLIC_DEPS
        gp::base_config
        gp::base_core
        gp::base_os
    PRIVATE_DEPS
        gp::build_version
        gp::contracts_settings
        nlohmann_json::nlohmann_json
        bcrypt
        crypt32
        ole32
        winhttp
        wintrust
)

target_compile_definitions(gp_services_updater PRIVATE
    GP_UPDATE_PUBLISHER=L"${GP_UPDATE_PUBLISHER}"
)
