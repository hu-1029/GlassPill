#include <gp/base/core/error.h>
#include <gp/engine/dwm/accent.h>

namespace gp::engine::dwm
{

namespace
{

PfnSetWindowCompositionAttribute ResolveSetWindowCompositionAttribute() noexcept
{
    HMODULE user32 = ::GetModuleHandleW(L"user32.dll");
    if (user32 == nullptr)
    {
        user32 = ::LoadLibraryW(L"user32.dll");
    }
    if (user32 == nullptr)
    {
        return nullptr;
    }

    return reinterpret_cast<PfnSetWindowCompositionAttribute>(
        ::GetProcAddress(user32, "SetWindowCompositionAttribute"));
}

} // namespace

PfnSetWindowCompositionAttribute GetSetWindowCompositionAttribute() noexcept
{
    // 借助 C++ 线程安全局部静态初始化一次解析并缓存函数指针，避免重复查找导出表。
    static const PfnSetWindowCompositionAttribute kCached = ResolveSetWindowCompositionAttribute();
    return kCached;
}

HRESULT SetAccentPolicy(HWND hwnd, const AccentPolicy& policy) noexcept
{
    if (hwnd == nullptr)
    {
        return E_INVALIDARG;
    }

    const PfnSetWindowCompositionAttribute setWindowCompositionAttribute = GetSetWindowCompositionAttribute();
    if (setWindowCompositionAttribute == nullptr)
    {
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }

    // WINDOWCOMPOSITIONATTRIBDATA::pvData 接收非常量指针，按值拷贝 16 字节结构体以规避 const_cast。
    AccentPolicy mutablePolicy = policy;
    WINDOWCOMPOSITIONATTRIBDATA data{
        kWcaAccentPolicy,
        &mutablePolicy,
        sizeof(mutablePolicy),
    };

    // 调用前清零线程错误码，避免系统失败却未覆写 LastError 时误读历史错误。
    ::SetLastError(ERROR_SUCCESS);
    if (setWindowCompositionAttribute(hwnd, &data) == FALSE)
    {
        return base::core::HResultFromLastError();
    }
    return S_OK;
}

} // namespace gp::engine::dwm
