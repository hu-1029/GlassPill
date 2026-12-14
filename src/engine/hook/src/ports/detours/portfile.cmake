# 与仓库基线的 Detours 版本及校验和保持一致。仅扩展静态库私有入口。
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)
vcpkg_from_github(
    OUT_SOURCE_PATH source
    REPO microsoft/Detours
    REF 9764cebcb1a75940e68fa83d6730ffaf0f669401
    SHA512 30f689a7f7dd3d762f1194ad8d7e05517678b754d6c0db297220f946485a8c8ec8a07cf5f3f893aabcc5623f64c81ee358e2a1c3ba23ba1fbd5856f6b3dd9eb7
    PATCHES defer-release.patch
)
vcpkg_build_nmake(
    SOURCE_PATH "${source}"
    PROJECT_SUBPATH src
    PROJECT_NAME Makefile
    OPTIONS "PROCESSOR_ARCHITECTURE=${VCPKG_TARGET_ARCHITECTURE}"
    OPTIONS_RELEASE DETOURS_CONFIG=Release
    OPTIONS_DEBUG DETOURS_CONFIG=Debug
)
set(build "${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}")
set(arch "${VCPKG_TARGET_ARCHITECTURE}")
if(NOT VCPKG_BUILD_TYPE STREQUAL "release")
    file(INSTALL "${build}-dbg/lib.${arch}Debug/" DESTINATION "${CURRENT_PACKAGES_DIR}/debug/lib")
    set(headers "${build}-dbg/include/")
endif()
if(NOT VCPKG_BUILD_TYPE STREQUAL "debug")
    file(INSTALL "${build}-rel/lib.${arch}Release/" DESTINATION "${CURRENT_PACKAGES_DIR}/lib")
    set(headers "${build}-rel/include/")
endif()
file(INSTALL "${headers}" DESTINATION "${CURRENT_PACKAGES_DIR}/include/detours")
vcpkg_install_copyright(FILE_LIST "${source}/LICENSE.md")
