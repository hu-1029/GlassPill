# 单元测试入口：按模块层动态加载已存在的测试子目录
enable_testing()

find_package(GTest CONFIG REQUIRED)
add_subdirectory(fixtures/hook_target)
add_subdirectory(fixtures/iat_target)
add_subdirectory(fixtures/symbol_target)

set(_gp_test_layers
    smoke
    base
    contracts
    engine
    services
    ui
    features
    apps
    tools
)

foreach(_layer IN LISTS _gp_test_layers)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/unit/${_layer}/CMakeLists.txt")
        add_subdirectory("unit/${_layer}")
    endif()
endforeach()
