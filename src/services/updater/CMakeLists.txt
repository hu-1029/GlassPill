find_package(nlohmann_json CONFIG REQUIRED)

set(GP_UPDATE_MANIFEST_URL "https://github.com/hu-1029/GlassPill/releases/latest/download/manifest.json"
    CACHE STRING "稳定版更新清单 HTTPS 地址")
set(GP_UPDATE_PUBLISHER "$ENV{GP_UPDATE_PUBLISHER}" CACHE STRING "更新包签名证书使用者 CN，留空时仅可检查")

gp_add_library(
    NAME services_updater
    SOURCES
        src/client.cpp
        src/manifest.cpp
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
    GP_UPDATE_MANIFEST_URL=L"${GP_UPDATE_MANIFEST_URL}"
    GP_UPDATE_PUBLISHER=L"${GP_UPDATE_PUBLISHER}"
)
