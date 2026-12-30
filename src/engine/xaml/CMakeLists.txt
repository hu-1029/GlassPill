find_package(cppwinrt CONFIG REQUIRED)

gp_add_library(
    NAME engine_xaml
    SOURCES
        src/early_attach.cpp
        src/element_mirror.cpp
        src/reinstall.cpp
        src/rule_engine.cpp
        src/rule_store.cpp
        src/selector.cpp
        src/tap_factory.cpp
        src/tree_relay.cpp
        src/tree_session.cpp
        src/ui_dispatcher.cpp
        src/xaml_animation.cpp
        src/xaml_host.cpp
        src/xaml_inspector.cpp
        src/xaml_property_writer.cpp
    PUBLIC_DEPS
        gp::base_config
        gp::base_core
    PRIVATE_DEPS
        gp::base_log
        gp::base_os
        gp::contracts_ids
        gp::engine_hook
        gp::engine_runtime
        gp::engine_safety
        Microsoft::CppWinRT
        oleaut32
        windowsapp
)
