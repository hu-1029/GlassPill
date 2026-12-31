if(NOT TARGET WIL::WIL)
    find_package(wil CONFIG REQUIRED)
endif()

set(_settings_root "${PROJECT_SOURCE_DIR}/src/apps/settings")

gp_add_test(
    NAME apps_settings
    SOURCES
        "${_settings_root}/settings.manifest"
        "${_settings_root}/settings.rc"
        settings_test.cpp
        taskbar_transparency_test.cpp
        "${_settings_root}/src/cli.cpp"
        "${_settings_root}/src/page_registry.cpp"
        "${_settings_root}/src/settings_shell.cpp"
        "${_settings_root}/src/shared_state_reader.cpp"
        "${_settings_root}/pages/about/about_page.cpp"
        "${_settings_root}/pages/about/update_panel.cpp"
        "${_settings_root}/pages/diagnostics/diagnostics_page.cpp"
        "${_settings_root}/pages/general/general_page.cpp"
        "${_settings_root}/pages/taskbar_transparency/taskbar_transparency_page.cpp"
        "${_settings_root}/pages/taskbar_transparency/taskbar_transparency_vm.cpp"
        "${_settings_root}/pages/taskbar_transparency/write_throttler.cpp"
    DEPS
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
        gp::services_registration
        gp::services_updater
        gp::ui_framework
        WIL::WIL
        advapi32
        ole32
        comctl32
        rstrtmgr
        shell32
        user32
)

target_include_directories(gp_test_apps_settings PRIVATE
    "${_settings_root}/src"
    "${_settings_root}/pages"
)
gp_embed_i18n(gp_test_apps_settings)
gp_embed_settings_resources(gp_test_apps_settings)
add_dependencies(gp_test_apps_settings gp_settings)
