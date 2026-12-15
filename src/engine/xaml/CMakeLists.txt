find_package(cppwinrt CONFIG REQUIRED)

gp_add_library(
    NAME engine_xaml
    SOURCES
        src/element_mirror.cpp
        src/tap_factory.cpp
        src/tree_session.cpp
        src/xaml_host.cpp
    PUBLIC_DEPS
        gp::base_core
    PRIVATE_DEPS
        gp::base_log
        gp::base_os
        gp::contracts_ids
        gp::engine_runtime
        gp::engine_safety
        Microsoft::CppWinRT
        oleaut32
        windowsapp
)
