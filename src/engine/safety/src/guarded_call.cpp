#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/engine/safety/guarded_call.h>

#include "exception_info.h"

#include <wil/result.h>

#include <new>

namespace gp::engine::safety::detail
{
namespace
{
// C++ catch 内不能使用 GetExceptionInformation。在搜索处理器时复制原始地址，
// 继续搜索以便外层 C++ 帧按动态类型处理，绝不在过滤器中分配或记日志。
int Observe(const EXCEPTION_POINTERS* pointers, ExceptionInfo& info) noexcept
{
    info = CopyException(*pointers->ExceptionRecord);
    return EXCEPTION_CONTINUE_SEARCH;
}

__declspec(noinline) HRESULT InvokeObserved(Callback callback, void* context, ExceptionInfo& info)
{
    __try
    {
        HRESULT result = S_OK;
        callback(context, result);
        return result;
    }
    __except (Observe(GetExceptionInformation(), info))
    {
        return E_UNEXPECTED;
    }
}

__declspec(noinline) HRESULT InvokeCpp(Callback callback, void* context, ExceptionInfo& info)
{
    ExceptionInfo observed{};
    try
    {
        return InvokeObserved(callback, context, observed);
    }
    catch (const wil::ResultException& ex)
    {
        info = observed;
        return ex.GetErrorCode();
    }
    catch (const std::bad_alloc&)
    {
        info = observed;
        return E_OUTOFMEMORY;
    }
    catch (...)
    {
        info = observed;
        return E_UNEXPECTED;
    }
}

int Filter(const EXCEPTION_POINTERS* pointers, ExceptionInfo& info) noexcept
{
    const auto& record = *pointers->ExceptionRecord;
    // 仅接管明确可隔离的故障。栈溢出、堆损坏、调试事件和未知异常仍交还系统。
    if ((record.ExceptionFlags & EXCEPTION_NONCONTINUABLE) != 0)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    switch (record.ExceptionCode)
    {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_INT_OVERFLOW:
    case EXCEPTION_FLT_DIVIDE_BY_ZERO:
    case EXCEPTION_FLT_INVALID_OPERATION:
    case EXCEPTION_FLT_OVERFLOW:
    case EXCEPTION_FLT_UNDERFLOW:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case EXCEPTION_DATATYPE_MISALIGNMENT:
        info = CopyException(record);
        return EXCEPTION_EXECUTE_HANDLER;
    default:
        return EXCEPTION_CONTINUE_SEARCH;
    }
}

// MSVC C2712：本帧不得持有需要析构的对象，也不能内联进带有 C++ 展开的帧。
__declspec(noinline) HRESULT InvokeSeh(Callback callback, void* context, ExceptionInfo& info) noexcept
{
    __try
    {
        return InvokeCpp(callback, context, info);
    }
    __except (Filter(GetExceptionInformation(), info))
    {
        return HRESULT_FROM_NT(static_cast<HRESULT>(info.code));
    }
}
} // namespace

HRESULT InvokeGuarded(std::string_view tag, Callback callback, void* context) noexcept
{
    ExceptionInfo info{};
    const HRESULT hr = InvokeSeh(callback, context, info);
    if (info.code != 0 && FAILED(hr))
    {
        NotifyException(info);
        HMODULE module = nullptr;
        ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                             reinterpret_cast<LPCWSTR>(info.address), &module);
        const auto path = module ? base::os::GetModulePath(module) : gp::Fail<std::wstring>(E_FAIL);
        const std::wstring_view name = path ? std::wstring_view(path.Value()) : L"<unknown>";
        const uintptr_t offset = module ? info.address - reinterpret_cast<uintptr_t>(module) : 0;
        GP_LOG_ERROR("safety", "guarded call '{}': code=0x{:08X} address=0x{:X} module={}+0x{:X} hr=0x{:08X}", tag,
                     info.code, info.address, name, offset, static_cast<uint32_t>(hr));
    }
    return hr;
}
} // namespace gp::engine::safety::detail
