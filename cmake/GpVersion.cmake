# 统一版本号与 Windows VERSIONINFO 资源生成模块
# 从 resources/version/version.json 读取唯一版本真源，生成 gp/version.h 及目标专属 .rc 资源。

include_guard(GLOBAL)

set(_gp_version_json_path "${CMAKE_SOURCE_DIR}/resources/version/version.json")
if(NOT EXISTS "${_gp_version_json_path}")
    message(FATAL_ERROR "GpVersion: 找不到版本配置文件 ${_gp_version_json_path}")
endif()

# 监听 version.json 变更，修改版本号后自动重新配置 CMake
set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_gp_version_json_path}")

file(READ "${_gp_version_json_path}" _gp_version_json)

string(JSON GP_VERSION_MAJOR GET "${_gp_version_json}" major)
string(JSON GP_VERSION_MINOR GET "${_gp_version_json}" minor)
string(JSON GP_VERSION_PATCH GET "${_gp_version_json}" patch)
string(JSON GP_VERSION_LABEL GET "${_gp_version_json}" label)
string(JSON GP_PRODUCT_NAME GET "${_gp_version_json}" product)
string(JSON GP_COMPANY_NAME GET "${_gp_version_json}" company)
string(JSON GP_COPYRIGHT GET "${_gp_version_json}" copyright)

# build 号取环境变量 GITHUB_RUN_NUMBER，本地或非数字值回退为 0
if(DEFINED ENV{GITHUB_RUN_NUMBER} AND "$ENV{GITHUB_RUN_NUMBER}" MATCHES "^[0-9]+$")
    set(GP_VERSION_BUILD "$ENV{GITHUB_RUN_NUMBER}")
else()
    set(GP_VERSION_BUILD "0")
endif()

set(GP_VERSION_STRING "${GP_VERSION_MAJOR}.${GP_VERSION_MINOR}.${GP_VERSION_PATCH}.${GP_VERSION_BUILD}")

# 获取当前短提交哈希，获取失败时回退为 unknown
execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE GP_GIT_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE _gp_git_result
)
if(NOT _gp_git_result EQUAL 0 OR "${GP_GIT_COMMIT}" STREQUAL "")
    set(GP_GIT_COMMIT "unknown")
endif()

# 在 project() 之后调用：生成 gp/version.h 并创建 gp_build_version / gp::build_version 目标
function(gp_setup_version_target)
    if(TARGET gp_build_version)
        return()
    endif()

    set(_generated_dir "${CMAKE_BINARY_DIR}/generated")
    set(_version_header "${_generated_dir}/gp/version.h")

    configure_file(
        "${CMAKE_SOURCE_DIR}/resources/version/version.h.in"
        "${_version_header}"
        @ONLY
    )

    add_library(gp_build_version INTERFACE)
    add_library(gp::build_version ALIAS gp_build_version)
    target_include_directories(gp_build_version INTERFACE "${_generated_dir}")
    # Ninja 可能无法识别本地化的 MSVC /showIncludes 输出。让构建号直接参与编译命令，
    # 防止增量打包仅更新 RC 资源，而宿主、加载器和安装操作仍按上一版运行。
    target_compile_definitions(gp_build_version INTERFACE GP_VERSION_BUILD=${GP_VERSION_BUILD})

    set_property(GLOBAL APPEND PROPERTY GP_ALL_TARGETS "gp_build_version")
endfunction()

# 为可执行文件或 DLL 目标生成并绑定 Windows VERSIONINFO 资源文件
# 用法：gp_add_version_resource(<target> DESCRIPTION "<文件说明>" ORIGINAL_FILENAME "<文件名>")
function(gp_add_version_resource target)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "gp_add_version_resource: 目标 '${target}' 不存在。")
    endif()

    set(_one_value_args DESCRIPTION ORIGINAL_FILENAME)
    cmake_parse_arguments(ARG "" "${_one_value_args}" "" ${ARGN})

    if(NOT ARG_DESCRIPTION)
        message(FATAL_ERROR "gp_add_version_resource(${target}): 缺少必需参数 DESCRIPTION。")
    endif()
    if(NOT ARG_ORIGINAL_FILENAME)
        message(FATAL_ERROR "gp_add_version_resource(${target}): 缺少必需参数 ORIGINAL_FILENAME。")
    endif()
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "gp_add_version_resource(${target}): 存在未识别参数: ${ARG_UNPARSED_ARGUMENTS}")
    endif()

    get_target_property(_target_type "${target}" TYPE)
    if(_target_type MATCHES "^(SHARED_LIBRARY|MODULE_LIBRARY)$")
        set(GP_RC_FILETYPE "VFT_DLL")
    else()
        set(GP_RC_FILETYPE "VFT_APP")
    endif()

    set(GP_RC_FILE_DESCRIPTION "${ARG_DESCRIPTION}")
    set(GP_RC_ORIGINAL_FILENAME "${ARG_ORIGINAL_FILENAME}")
    get_filename_component(GP_RC_INTERNAL_NAME "${ARG_ORIGINAL_FILENAME}" NAME_WE)

    set(_rc_output "${CMAKE_BINARY_DIR}/generated/rc/${target}_version.rc")
    configure_file(
        "${CMAKE_SOURCE_DIR}/resources/version/version.rc.in"
        "${_rc_output}"
        @ONLY
    )

    target_sources("${target}" PRIVATE "${_rc_output}")
endfunction()
