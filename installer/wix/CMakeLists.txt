# 仅嵌入 MSI 的 Binary 和 MsiEmbeddedUI 表，不向安装目录部署辅助 DLL。
gp_add_shared_library(
    NAME installer_actions
    OUTPUT_NAME GlassPillInstallerActions
    VERSION_DESCRIPTION "GlassPill Installer Actions"
    SOURCES upgrade.cpp maintenance.cpp maintenance.rc loader_ui.cpp
    DEPS gp::base_os gp::contracts_ids gp::build_version gp::services_registration msi ole32 advapi32 user32 rstrtmgr
)
target_include_directories(gp_installer_actions PRIVATE "${PROJECT_SOURCE_DIR}/resources/icons")
set_property(SOURCE maintenance.rc APPEND PROPERTY OBJECT_DEPENDS "${PROJECT_SOURCE_DIR}/resources/icons/glasspill.ico")
