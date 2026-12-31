if(NOT TARGET WIL::WIL)
    find_package(wil CONFIG REQUIRED)
endif()

gp_add_executable(
    NAME settings
    WIN32
    OUTPUT_NAME GlassPillSettings
    VERSION_DESCRIPTION "GlassPill Settings"
    SOURCES
        settings.manifest
        settings.rc
        src/cli.cpp
        src/main.cpp
        src/page_registry.cpp
        src/settings_shell.cpp
        src/shared_state_reader.cpp
        pages/about/about_page.cpp
        pages/about/update_panel.cpp
        pages/diagnostics/diagnostics_page.cpp
        pages/general/general_page.cpp
        pages/taskbar_transparency/taskbar_transparency_page.cpp
        pages/taskbar_transparency/taskbar_transparency_vm.cpp
        pages/taskbar_transparency/write_throttler.cpp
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
        comctl32
        rstrtmgr
        shell32
        user32
)

target_include_directories(gp_settings PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/pages")
# 自检与设置程序使用完全相同的资源，离开安装目录也能阅读许可全文。
function(gp_embed_settings_resources target)
    target_include_directories(${target} PRIVATE
        "$<$<COMPILE_LANGUAGE:RC>:${PROJECT_SOURCE_DIR}/resources/icons;${PROJECT_SOURCE_DIR}>")
    set_property(SOURCE "${PROJECT_SOURCE_DIR}/src/apps/settings/settings.rc" APPEND PROPERTY OBJECT_DEPENDS
        "${PROJECT_SOURCE_DIR}/resources/icons/glasspill.ico"
        "${PROJECT_SOURCE_DIR}/LICENSE"
        "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.txt")
endfunction()
gp_embed_settings_resources(gp_settings)
gp_embed_i18n(gp_settings)
