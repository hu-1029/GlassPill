cmake_minimum_required(VERSION 3.28)

# 预先加载版本号元信息，用于初始化 project(VERSION ...)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")
include(GpVersion)

project(GlassPill
    VERSION "${GP_VERSION_MAJOR}.${GP_VERSION_MINOR}.${GP_VERSION_PATCH}"
    LANGUAGES CXX RC
)

# 本项目仅面向 Windows MSVC 工具链构建
if(NOT MSVC)
    message(FATAL_ERROR "GlassPill 仅支持 MSVC 编译器。")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 统一使用静态 CRT，避免运行时依赖外部 VC++ Redistributable
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# 统一产物输出目录：可执行文件与 DLL 输出至 bin，静态库输出至 lib
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# 引入项目自定义 CMake 模块并生成版本头文件目标
gp_setup_version_target()
include(GpCompilerOptions)
include(GpI18n)
include(GpModule)

option(GP_BUILD_TESTS "Build unit tests" ON)

add_subdirectory(src)
add_subdirectory(installer/wix)
add_subdirectory(tools/smoke)
add_subdirectory(tools/sym_probe)
add_subdirectory(tools/xaml_dump)
add_subdirectory(tools/ui_gallery)

if(GP_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
