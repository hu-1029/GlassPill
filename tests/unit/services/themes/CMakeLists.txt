find_package(wil CONFIG REQUIRED)

gp_add_test(
    NAME services_themes
    SOURCES
        local_package_test.cpp
    DEPS
        gp::services_themes
        gp::services_profile
        gp::contracts_ipc
        WIL::WIL
        ole32
)
