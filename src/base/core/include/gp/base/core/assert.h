#pragma once

// 进程安全断言工具：Debug 下输出诊断并触发调试断点，Release 下仅输出到调试器并继续运行，绝不终止进程。

#if defined(_DEBUG)
#include <intrin.h>
#endif

namespace gp::base::core
{

/// 将断言失败信息格式化并写入 Windows 调试输出（OutputDebugStringW）。
/// 内部仅使用固定栈缓冲，不分配堆内存且永不抛异常；任何空指针参数都会安全降级为空字符串，绝不终止进程。
void ReportAssertFailure(const char* expression, const char* file, int line, const char* function) noexcept;

namespace detail
{

/// 将断言条件转为运行时布尔值，避免常量条件表达式在 MSVC /W4 下触发 C4127 警告。
/// 永不失败、永不抛异常。
inline bool EvaluateAssertCondition(bool condition) noexcept
{
    return condition;
}

} // namespace detail

} // namespace gp::base::core

/// 检查不变量 cond 是否成立。
/// 失败行为：
/// - Debug 构建：先通过 OutputDebugStringW 输出断言位置与表达式，再调用 __debugbreak() 中断到调试器。
/// - Release 构建：通过 OutputDebugStringW 记录失败信息后继续执行，绝不调用 abort/terminate 终止宿主进程。
#if defined(_DEBUG)
#define GP_ASSERT(cond)                                                                                                \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!::gp::base::core::detail::EvaluateAssertCondition(static_cast<bool>(cond)))                               \
        {                                                                                                              \
            ::gp::base::core::ReportAssertFailure(#cond, __FILE__, __LINE__, __func__);                                \
            __debugbreak();                                                                                            \
        }                                                                                                              \
    } while (false)
#else
#define GP_ASSERT(cond)                                                                                                \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!::gp::base::core::detail::EvaluateAssertCondition(static_cast<bool>(cond)))                               \
        {                                                                                                              \
            ::gp::base::core::ReportAssertFailure(#cond, __FILE__, __LINE__, __func__);                                \
        }                                                                                                              \
    } while (false)
#endif
