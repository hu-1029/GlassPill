# contracts/ipc：宿主与引擎共享状态布局及跨进程交互协议契约（仅头文件）

gp_add_library(
    NAME contracts_ipc
    INTERFACE
    PUBLIC_DEPS
        gp::base_core
        gp::base_ipc
        gp::contracts_ids
)
