# 多语言 JSON 资源嵌入模块
# 提供 gp_embed_i18n(<target>) 函数，在构建时将 zh-CN.json / en-US.json 编译为 RCDATA 嵌入目标可执行文件。

include_guard(GLOBAL)

# 为指定可执行文件或 DLL 目标嵌入中英双语 JSON 资源（RCDATA: GP_I18N_ZH_CN / GP_I18N_EN_US）
# 用法：gp_embed_i18n(<target> [ZH_CN <路径>] [EN_US <路径>])
function(gp_embed_i18n target)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "gp_embed_i18n: 目标 '${target}' 不存在。")
    endif()

    set(_one_value_args ZH_CN EN_US)
    cmake_parse_arguments(ARG "" "${_one_value_args}" "" ${ARGN})

    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "gp_embed_i18n(${target}): 存在未识别参数: ${ARG_UNPARSED_ARGUMENTS}")
    endif()

    set(_zh_path "${ARG_ZH_CN}")
    if(NOT _zh_path)
        set(_zh_path "${CMAKE_SOURCE_DIR}/resources/i18n/zh-CN.json")
    endif()

    set(_en_path "${ARG_EN_US}")
    if(NOT _en_path)
        set(_en_path "${CMAKE_SOURCE_DIR}/resources/i18n/en-US.json")
    endif()

    if(NOT EXISTS "${_zh_path}")
        message(FATAL_ERROR "gp_embed_i18n(${target}): 找不到简体中文资源文件 ${_zh_path}")
    endif()
    if(NOT EXISTS "${_en_path}")
        message(FATAL_ERROR "gp_embed_i18n(${target}): 找不到英文资源文件 ${_en_path}")
    endif()

    # RC 资源路径统一使用正斜杠，避免反斜杠被 rc.exe 当作字符串转义字符解析
    file(TO_CMAKE_PATH "${_zh_path}" GP_I18N_ZH_CN_PATH)
    file(TO_CMAKE_PATH "${_en_path}" GP_I18N_EN_US_PATH)

    set(_rc_output "${CMAKE_BINARY_DIR}/generated/rc/${target}_i18n.rc")
    configure_file(
        "${CMAKE_SOURCE_DIR}/resources/i18n/i18n.rc.in"
        "${_rc_output}"
        @ONLY
    )

    # 声明 RCDATA 外部文件依赖，确保编辑 JSON 词条后增量构建自动重新编译并链接资源
    set_source_files_properties("${_rc_output}" PROPERTIES
        OBJECT_DEPENDS "${_zh_path};${_en_path}"
    )

    target_sources("${target}" PRIVATE "${_rc_output}")
endfunction()
