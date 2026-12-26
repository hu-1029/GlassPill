# 仅嵌入 MSI 的 Binary 表，不向安装目录部署辅助 DLL。
gp_add_shared_library(
    NAME installer_actions
    OUTPUT_NAME GlassPillInstallerActions
    SOURCES upgrade.cpp
    DEPS gp::base_os gp::contracts_ids gp::build_version msi ole32
)
