find_package(nlohmann_json CONFIG REQUIRED)

add_library(gp_tool_xaml_dump_core STATIC
    src/cli_options.cpp
    src/dump_format.cpp
)
target_include_directories(gp_tool_xaml_dump_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(gp_tool_xaml_dump_core PUBLIC
    gp::base_core
    gp::base_os
    gp::engine_xaml
    nlohmann_json::nlohmann_json
)
gp_apply_compiler_options(gp_tool_xaml_dump_core)
set_target_properties(gp_tool_xaml_dump_core PROPERTIES FOLDER "tools")
set_property(GLOBAL APPEND PROPERTY GP_ALL_TARGETS gp_tool_xaml_dump_core)

gp_add_shared_library(
    NAME xaml_dump_tap
    OUTPUT_NAME xaml_dump_tap
    DEF_FILE src/xaml_dump_tap.def
    SOURCES
        src/tap_dll.cpp
    DEPS
        gp_tool_xaml_dump_core
        gp::base_core
        gp::base_ipc
        gp::base_log
        gp::base_os
        gp::contracts_ids
        gp::engine_runtime
        gp::engine_safety
        gp::engine_xaml
        nlohmann_json::nlohmann_json
        ole32
    VERSION_DESCRIPTION "GlassPill 任务栏 XAML 可视树导出 TAP"
)

gp_add_executable(
    NAME xaml_dump
    OUTPUT_NAME xaml_dump
    SOURCES
        src/main.cpp
    DEPS
        gp_tool_xaml_dump_core
        gp::base_core
        gp::base_ipc
        gp::base_os
        nlohmann_json::nlohmann_json
    VERSION_DESCRIPTION "GlassPill 任务栏 XAML 可视树导出工具"
)
