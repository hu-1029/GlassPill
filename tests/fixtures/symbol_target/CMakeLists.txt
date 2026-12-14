gp_add_shared_library(
    NAME symbol_target
    SOURCES symbol_target.cpp
    DEPS gp::base_core
)

set_target_properties(gp_symbol_target PROPERTIES
    PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)
