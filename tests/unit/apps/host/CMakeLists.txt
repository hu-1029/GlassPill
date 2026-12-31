set(_host_src "${PROJECT_SOURCE_DIR}/src/apps/host/src")

gp_add_test(
    NAME apps_host
    SOURCES
        conflict_detector_test.cpp
        diagnostics_test.cpp
        "${_host_src}/diagnostic_archive.cpp"
        host_test.cpp
        supervisor_test.cpp
        "${_host_src}/cli.cpp"
        "${_host_src}/conflict_detector.cpp"
        "${_host_src}/engine_supervisor.cpp"
        "${_host_src}/event_loop.cpp"
        "${_host_src}/host_ipc.cpp"
        "${_host_src}/message_window.cpp"
        "${_host_src}/tray_icon.cpp"
    DEPS
        gp::base_core
        gp::base_i18n
        gp::base_ipc
        gp::base_log
        gp::base_os
        gp::build_version
        gp::contracts_ids
        gp::contracts_ipc
        ole32
        psapi
        shell32
        user32
)

target_include_directories(gp_test_apps_host PRIVATE "${_host_src}")
gp_embed_i18n(gp_test_apps_host)
add_dependencies(gp_test_apps_host gp_host)
