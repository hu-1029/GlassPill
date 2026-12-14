gp_add_shared_library(
    NAME hook_target
    SOURCES hook_target.cpp
)

# 公共编译选项已启用 /Zi 和 /DEBUG:FULL，保持完整 PDB 与测试 DLL 同目录。
set_target_properties(gp_hook_target PROPERTIES
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)
