# 模块化 CMake 目标创建函数
# 统一封装静态库、接口库、可执行文件与动态库的命名、目录规范、编译选项与全局登记。

include_guard(GLOBAL)

include(GpCompilerOptions)
include(GpVersion)
include(GoogleTest)

set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# 内部辅助函数：根据源路径或模块名推导 IDE 视图文件夹名称
function(_gp_resolve_folder out_var name)
    file(RELATIVE_PATH _rel_path "${CMAKE_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
    if(_rel_path MATCHES "^src/([^/]+)")
        set("${out_var}" "${CMAKE_MATCH_1}" PARENT_SCOPE)
    elseif(_rel_path MATCHES "^tools(/|$)")
        set("${out_var}" "tools" PARENT_SCOPE)
    elseif(_rel_path MATCHES "^tests(/|$)")
        set("${out_var}" "tests" PARENT_SCOPE)
    elseif(name MATCHES "^([^_]+)_")
        set("${out_var}" "${CMAKE_MATCH_1}" PARENT_SCOPE)
    else()
        set("${out_var}" "${name}" PARENT_SCOPE)
    endif()
endfunction()

# 创建库目标（静态库或仅头文件 INTERFACE 库）
# 用法：gp_add_library(NAME <层_模块> [INTERFACE] [SOURCES ...] [PUBLIC_DEPS ...] [PRIVATE_DEPS ...])
function(gp_add_library)
    set(_options INTERFACE)
    set(_one_value_args NAME)
    set(_multi_value_args SOURCES PUBLIC_DEPS PRIVATE_DEPS)
    cmake_parse_arguments(ARG "${_options}" "${_one_value_args}" "${_multi_value_args}" ${ARGN})

    if(NOT ARG_NAME)
        message(FATAL_ERROR "gp_add_library: 缺少必需参数 NAME。")
    endif()
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "gp_add_library(${ARG_NAME}): 存在未识别参数: ${ARG_UNPARSED_ARGUMENTS}")
    endif()

    set(_target "gp_${ARG_NAME}")
    set(_alias "gp::${ARG_NAME}")

    if(ARG_INTERFACE)
        if(ARG_SOURCES)
            message(FATAL_ERROR "gp_add_library(${ARG_NAME}): INTERFACE 库不应指定 SOURCES。")
        endif()
        if(ARG_PRIVATE_DEPS)
            message(FATAL_ERROR "gp_add_library(${ARG_NAME}): INTERFACE 库请使用 PUBLIC_DEPS 而非 PRIVATE_DEPS。")
        endif()

        add_library("${_target}" INTERFACE)
        add_library("${_alias}" ALIAS "${_target}")

        target_include_directories("${_target}" INTERFACE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
        )

        if(ARG_PUBLIC_DEPS)
            target_link_libraries("${_target}" INTERFACE ${ARG_PUBLIC_DEPS})
        endif()
    else()
        if(NOT ARG_SOURCES)
            message(FATAL_ERROR "gp_add_library(${ARG_NAME}): 非 INTERFACE 库必须提供 SOURCES。")
        endif()

        add_library("${_target}" STATIC ${ARG_SOURCES})
        add_library("${_alias}" ALIAS "${_target}")

        target_include_directories("${_target}"
            PUBLIC
                "${CMAKE_CURRENT_SOURCE_DIR}/include"
            PRIVATE
                "${CMAKE_CURRENT_SOURCE_DIR}/src"
        )

        if(ARG_PUBLIC_DEPS)
            target_link_libraries("${_target}" PUBLIC ${ARG_PUBLIC_DEPS})
        endif()
        if(ARG_PRIVATE_DEPS)
            target_link_libraries("${_target}" PRIVATE ${ARG_PRIVATE_DEPS})
        endif()

        gp_apply_compiler_options("${_target}")

        # 优先按模块名前缀提取层名作为 FOLDER，保持与 module-map 命名一致
        if(ARG_NAME MATCHES "^([^_]+)_")
            set(_folder "${CMAKE_MATCH_1}")
        else()
            _gp_resolve_folder(_folder "${ARG_NAME}")
        endif()
        set_target_properties("${_target}" PROPERTIES FOLDER "${_folder}")
    endif()

    set_property(GLOBAL APPEND PROPERTY GP_ALL_TARGETS "${_target}")
endfunction()

# 创建可执行文件目标
# 用法：gp_add_executable(NAME <名> [WIN32] SOURCES ... [DEPS ...] [OUTPUT_NAME <文件名>] [VERSION_DESCRIPTION "<说明>"])
function(gp_add_executable)
    set(_options WIN32)
    set(_one_value_args NAME OUTPUT_NAME VERSION_DESCRIPTION)
    set(_multi_value_args SOURCES DEPS)
    cmake_parse_arguments(ARG "${_options}" "${_one_value_args}" "${_multi_value_args}" ${ARGN})

    if(NOT ARG_NAME)
        message(FATAL_ERROR "gp_add_executable: 缺少必需参数 NAME。")
    endif()
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "gp_add_executable(${ARG_NAME}): 必须提供 SOURCES。")
    endif()
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "gp_add_executable(${ARG_NAME}): 存在未识别参数: ${ARG_UNPARSED_ARGUMENTS}")
    endif()

    set(_target "gp_${ARG_NAME}")

    if(ARG_WIN32)
        add_executable("${_target}" WIN32 ${ARG_SOURCES})
    else()
        add_executable("${_target}" ${ARG_SOURCES})
    endif()

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_include_directories("${_target}" PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    endif()

    if(ARG_DEPS)
        target_link_libraries("${_target}" PRIVATE ${ARG_DEPS})
    endif()

    if(ARG_OUTPUT_NAME)
        set_target_properties("${_target}" PROPERTIES OUTPUT_NAME "${ARG_OUTPUT_NAME}")
    endif()

    if(NOT ARG_OUTPUT_NAME)
        set(ARG_OUTPUT_NAME "${_target}")
    endif()
    if(NOT ARG_VERSION_DESCRIPTION)
        set(ARG_VERSION_DESCRIPTION "GlassPill ${ARG_NAME}")
    endif()
    gp_add_version_resource("${_target}"
        DESCRIPTION "${ARG_VERSION_DESCRIPTION}"
        ORIGINAL_FILENAME "${ARG_OUTPUT_NAME}.exe"
    )

    gp_apply_compiler_options("${_target}")

    _gp_resolve_folder(_folder "${ARG_NAME}")
    set_target_properties("${_target}" PROPERTIES FOLDER "${_folder}")

    set_property(GLOBAL APPEND PROPERTY GP_ALL_TARGETS "${_target}")
endfunction()

# 创建动态链接库目标（DLL）
# 用法：gp_add_shared_library(NAME <名> SOURCES ... [DEPS ...] [DEF_FILE <.def>] [OUTPUT_NAME <文件名>] [VERSION_DESCRIPTION "<说明>"])
function(gp_add_shared_library)
    set(_options "")
    set(_one_value_args NAME DEF_FILE OUTPUT_NAME VERSION_DESCRIPTION)
    set(_multi_value_args SOURCES DEPS)
    cmake_parse_arguments(ARG "${_options}" "${_one_value_args}" "${_multi_value_args}" ${ARGN})

    if(NOT ARG_NAME)
        message(FATAL_ERROR "gp_add_shared_library: 缺少必需参数 NAME。")
    endif()
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "gp_add_shared_library(${ARG_NAME}): 必须提供 SOURCES。")
    endif()
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "gp_add_shared_library(${ARG_NAME}): 存在未识别参数: ${ARG_UNPARSED_ARGUMENTS}")
    endif()

    set(_target "gp_${ARG_NAME}")
    set(_all_sources ${ARG_SOURCES})
    if(ARG_DEF_FILE)
        list(APPEND _all_sources "${ARG_DEF_FILE}")
    endif()

    add_library("${_target}" SHARED ${_all_sources})

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/include")
        target_include_directories("${_target}" PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src")
        target_include_directories("${_target}" PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    endif()

    if(ARG_DEPS)
        target_link_libraries("${_target}" PRIVATE ${ARG_DEPS})
    endif()

    if(ARG_OUTPUT_NAME)
        set_target_properties("${_target}" PROPERTIES OUTPUT_NAME "${ARG_OUTPUT_NAME}")
    endif()

    if(NOT ARG_OUTPUT_NAME)
        set(ARG_OUTPUT_NAME "${_target}")
    endif()
    if(NOT ARG_VERSION_DESCRIPTION)
        set(ARG_VERSION_DESCRIPTION "GlassPill ${ARG_NAME}")
    endif()
    gp_add_version_resource("${_target}"
        DESCRIPTION "${ARG_VERSION_DESCRIPTION}"
        ORIGINAL_FILENAME "${ARG_OUTPUT_NAME}.dll"
    )

    gp_apply_compiler_options("${_target}")

    _gp_resolve_folder(_folder "${ARG_NAME}")
    set_target_properties("${_target}" PROPERTIES FOLDER "${_folder}")

    set_property(GLOBAL APPEND PROPERTY GP_ALL_TARGETS "${_target}")
endfunction()

# 创建单元测试可执行目标并自动注册到 CTest
# 用法：gp_add_test(NAME <层_模块> SOURCES ... [DEPS ...] [LABELS ...])
function(gp_add_test)
    set(_options "")
    set(_one_value_args NAME)
    set(_multi_value_args SOURCES DEPS LABELS)
    cmake_parse_arguments(ARG "${_options}" "${_one_value_args}" "${_multi_value_args}" ${ARGN})

    if(NOT ARG_NAME)
        message(FATAL_ERROR "gp_add_test: 缺少必需参数 NAME。")
    endif()
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "gp_add_test(${ARG_NAME}): 必须提供 SOURCES。")
    endif()
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "gp_add_test(${ARG_NAME}): 存在未识别参数: ${ARG_UNPARSED_ARGUMENTS}")
    endif()

    if(NOT TARGET GTest::gtest_main)
        find_package(GTest CONFIG REQUIRED)
    endif()

    set(_target "gp_test_${ARG_NAME}")
    add_executable("${_target}" ${ARG_SOURCES})

    gp_add_version_resource("${_target}"
        DESCRIPTION "GlassPill Tests - ${ARG_NAME}"
        ORIGINAL_FILENAME "${_target}.exe"
    )
    target_link_libraries("${_target}" PRIVATE
        GTest::gtest_main
        ${ARG_DEPS}
    )

    gp_apply_compiler_options("${_target}")

    set(_labels "${ARG_LABELS}")
    if(NOT _labels)
        set(_labels "unit")
    endif()

    # 延迟至运行测试前发现用例，避免配置或编译阶段执行目标二进制
    gtest_discover_tests("${_target}"
        DISCOVERY_MODE PRE_TEST
        PROPERTIES
            LABELS "${_labels}"
    )

    set_target_properties("${_target}" PROPERTIES FOLDER "tests")
    set_property(GLOBAL APPEND PROPERTY GP_ALL_TARGETS "${_target}")
endfunction()
