find_package(nlohmann_json CONFIG REQUIRED)

gp_add_library(
    NAME services_updater
    SOURCES
        src/manifest.cpp
        src/https.cpp
        src/updater.cpp
        src/verifier.cpp
    PUBLIC_DEPS
        gp::base_core
        gp::base_os
    PRIVATE_DEPS
        nlohmann_json::nlohmann_json
        bcrypt
        crypt32
        ole32
        winhttp
        wintrust
)
