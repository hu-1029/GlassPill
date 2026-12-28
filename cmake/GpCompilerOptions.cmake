# 统一编译与链接选项模块
# 为所有 GlassPill 目标施加一致的安全加固、警告门禁与目标平台宏配置。

include_guard(GLOBAL)

function(gp_apply_compiler_options target)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "gp_apply_compiler_options: 目标 '${target}' 不存在。")
    endif()

    get_target_property(_target_type "${target}" TYPE)
    if(_target_type STREQUAL "INTERFACE_LIBRARY")
        return()
    endif()

    # __FILE__ 也会进入断言和第三方头文件的诊断字符串，保留相对位置供排查。
    cmake_path(NATIVE_PATH PROJECT_SOURCE_DIR _source_root)
    # 统一 MSVC 编译选项：高警告级别并视为错误、严格标准一致性与安全缓解措施
    set(_compile_options
        /W4
        /WX
        /permissive-
        /utf-8
        /Zc:__cplusplus
        /Zc:preprocessor
        /EHsc
        /sdl
        /guard:cf
        /Qspectre
        /Zi
        /FC
        "/d1trimfile:${_source_root}"
    )

    # Ninja 本身已按文件级并行调度编译，无需启用 /MP
    if(NOT CMAKE_GENERATOR MATCHES "Ninja")
        list(APPEND _compile_options /MP)
    endif()

    # 仅对 C/C++ 编译生效，避免把 cl.exe 选项传递给 Windows 资源编译器 rc.exe
    target_compile_options("${target}" PRIVATE
        $<$<COMPILE_LANGUAGE:C,CXX>:${_compile_options}>
    )

    # 统一目标平台与 Windows 头文件宏定义（最低面向 Windows 11 22H2 / Build 22621）
    target_compile_definitions("${target}" PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _WIN32_WINNT=0x0A00
        NTDDI_VERSION=0x0A00000C
    )

    # 仅对最终链接产物（EXE / DLL）应用安全链接选项
    if(_target_type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY)$")
        set(_link_options
            /DEBUG:FULL
            /RELEASE
            /PDBALTPATH:%_PDB%
            /INCREMENTAL:NO
            /guard:cf
            /DYNAMICBASE
            # Release / RelWithDebInfo 开启未引用节裁剪与相同代码折叠；Debug 关闭 /OPT:ICF 便于调试
            $<$<NOT:$<CONFIG:Debug>>:/OPT:REF>
            $<$<NOT:$<CONFIG:Debug>>:/OPT:ICF>
            $<$<CONFIG:Debug>:/OPT:NOICF>
        )

        # 使用编译器真实目标架构识别 x64，避免交叉编译 ARM64 时误读宿主机处理器架构
        string(TOLOWER "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" _gp_target_arch)
        if(_gp_target_arch STREQUAL "x64")
            list(APPEND _link_options
                # 内联挂钩使用动态跳板，不能声明这些映像兼容 CET 影子栈。
                $<IF:$<BOOL:$<TARGET_PROPERTY:GP_INLINE_HOOKS>>,/CETCOMPAT:NO,/CETCOMPAT>
                /HIGHENTROPYVA
            )
        endif()

        target_link_options("${target}" PRIVATE ${_link_options})
    endif()
endfunction()
