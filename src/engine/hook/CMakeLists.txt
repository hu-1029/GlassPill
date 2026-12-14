find_path(DETOURS_INCLUDE_DIRS "detours/detours.h" REQUIRED)
find_library(DETOURS_LIBRARY NAMES detours REQUIRED)

gp_add_library(
    NAME engine_hook
    SOURCES
        src/hook_registry.cpp
        src/transaction.cpp
    PUBLIC_DEPS
        gp::base_core
    PRIVATE_DEPS
        gp::base_log
        gp::base_os
        gp::engine_safety
        ${DETOURS_LIBRARY}
)
target_include_directories(gp_engine_hook PRIVATE "${DETOURS_INCLUDE_DIRS}")
