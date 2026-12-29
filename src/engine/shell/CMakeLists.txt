# engine/shell：Shell 窗口定位、显示器拓扑查询与状态事件源

gp_add_library(
    NAME engine_shell
    SOURCES
        src/monitor.cpp
        src/process_name_cache.cpp
        src/shell_aggregator.cpp
        src/shell_state.cpp
        src/shell_surfaces.cpp
        src/taskbar_locator.cpp
    PUBLIC_DEPS
        gp::base_core
        gp::contracts_ipc
    PRIVATE_DEPS
        gp::base_os
        gp::engine_runtime
        gp::engine_safety
        comctl32
        dwmapi
        shcore
        user32
        wtsapi32
)
