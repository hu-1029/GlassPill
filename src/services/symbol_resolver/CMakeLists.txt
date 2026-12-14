gp_add_library(
    NAME services_symbol_resolver
    SOURCES
        src/pdb_downloader.cpp
        src/pdb_parser.cpp
        src/request_processor.cpp
    PUBLIC_DEPS
        gp::base_core
        gp::base_pe
        gp::contracts_ids
    PRIVATE_DEPS
        gp::base_ipc
        gp::base_log
        gp::base_os
        dbghelp
        winhttp
)
