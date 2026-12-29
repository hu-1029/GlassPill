find_package(nlohmann_json CONFIG REQUIRED)

gp_add_executable(
    NAME host
    WIN32
    OUTPUT_NAME GlassPill
    VERSION_DESCRIPTION "GlassPill"
    SOURCES
        host.manifest
        host.rc
        src/cli.cpp
        src/diagnostic_archive.cpp
        src/diagnostic_report.cpp
        src/diagnostics.cpp
        src/conflict_detector.cpp
        src/engine_supervisor.cpp
        src/event_loop.cpp
        src/host_ipc.cpp
        src/main.cpp
        src/message_window.cpp
        src/supervisor.cpp
        src/tray_icon.cpp
    DEPS
        nlohmann_json::nlohmann_json
        gp::base_config
        gp::base_core
        gp::base_i18n
        gp::base_ipc
        gp::base_log
        gp::base_os
        gp::build_version
        gp::contracts_ids
        gp::contracts_ipc
        gp::contracts_settings
        gp::services_autostart
        gp::services_displays
        gp::services_injector
        gp::services_registration
        gp::services_symbol_resolver
        gp::services_updater
        advapi32
        shcore
        dwmapi
        psapi
        shell32
        user32
)

target_include_directories(gp_host PRIVATE "${PROJECT_SOURCE_DIR}/resources/icons")
set_property(SOURCE host.rc APPEND PROPERTY OBJECT_DEPENDS
    "${PROJECT_SOURCE_DIR}/resources/icons/glasspill.ico"
    "${PROJECT_SOURCE_DIR}/resources/icons/tray_light.ico"
    "${PROJECT_SOURCE_DIR}/resources/icons/tray_dark.ico"
    "${PROJECT_SOURCE_DIR}/resources/icons/tray_light_paused.ico"
    "${PROJECT_SOURCE_DIR}/resources/icons/tray_dark_paused.ico"
    "${PROJECT_SOURCE_DIR}/resources/icons/tray_light_safe.ico"
    "${PROJECT_SOURCE_DIR}/resources/icons/tray_dark_safe.ico"
)
gp_embed_i18n(gp_host)
