# 按五层架构自底向上注册各层子目录（L0 -> L1 -> L2 -> L3 -> L4）
# 仅在对应层存在 CMakeLists.txt 时引入，新增模块只需在对应层的 CMakeLists.txt 中追加一行。

set(_gp_layers
    base
    contracts
    engine
    services
    ui
    features
    apps
)

foreach(_layer IN LISTS _gp_layers)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_layer}/CMakeLists.txt")
        add_subdirectory("${_layer}")
    endif()
endforeach()
