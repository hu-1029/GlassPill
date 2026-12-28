find_package(nlohmann_json CONFIG REQUIRED)

gp_add_test(
    NAME tools_xaml_dump
    SOURCES
        xaml_dump/xaml_dump_test.cpp
    DEPS
        gp_tool_xaml_dump_core
        gp::base_core
        gp::base_os
        gp::engine_xaml
        nlohmann_json::nlohmann_json
        ole32
)

add_dependencies(gp_test_tools_xaml_dump gp_xaml_dump_tap gp_xaml_dump)
file(RELATIVE_PATH _bin "${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
target_compile_definitions(gp_test_tools_xaml_dump PRIVATE
    GP_XAML_DUMP_TAP_PATH="${_bin}/$<TARGET_FILE_NAME:gp_xaml_dump_tap>"
)
