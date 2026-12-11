# smoke 为工具链验证程序，不属于产品模块，允许直接链接第三方基础库以验证 vcpkg 集成
find_package(wil CONFIG REQUIRED)
find_package(cppwinrt CONFIG REQUIRED)
find_path(DETOURS_INCLUDE_DIRS "detours/detours.h" REQUIRED)
find_library(DETOURS_LIBRARY NAMES detours REQUIRED)

gp_add_executable(
    NAME smoke
    SOURCES
        main.cpp
    DEPS
        gp::build_version
        WIL::WIL
        Microsoft::CppWinRT
        ${DETOURS_LIBRARY}
        windowsapp
    VERSION_DESCRIPTION "GlassPill 工具链验证程序"
)

target_include_directories(gp_smoke PRIVATE "${DETOURS_INCLUDE_DIRS}")
