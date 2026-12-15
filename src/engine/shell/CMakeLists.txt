# engine/shell：主副屏任务栏、Shell 界面窗口定位与显示器拓扑查询静态库

gp_add_library(
    NAME engine_shell
    SOURCES
        src/monitor.cpp
        src/process_name_cache.cpp
        src/shell_surfaces.cpp
        src/taskbar_locator.cpp
    PUBLIC_DEPS
        gp::base_core
    PRIVATE_DEPS
        gp::base_os
        dwmapi
        shcore
        user32
)
