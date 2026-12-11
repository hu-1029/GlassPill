// 工具链健康检查程序：用于验证云端 MSVC 编译器、C++20 标准、目标架构
// 以及 vcpkg 提供的 WIL、Microsoft Detours、C++/WinRT 集成链路是否正常。

#include <gp/version.h>

// detours.h 依赖 windows.h 提前声明基础 Win32 类型，固定包含顺序
// clang-format off
#include <windows.h>
#include <detours/detours.h>
// clang-format on

#include <wil/resource.h>
#include <winrt/Windows.Foundation.h>

#include <iostream>
#include <string>

namespace
{

constexpr const char* GetTargetArch() noexcept
{
#if defined(_M_ARM64)
    return "ARM64";
#elif defined(_M_X64)
    return "x64";
#else
    return "unknown";
#endif
}

} // namespace

int main()
{
    std::cout << "GlassPill toolchain OK" << std::endl;
    std::cout << "Version: " << GP_VERSION_STRING << " (" << GP_VERSION_LABEL << ")" << std::endl;
    std::cout << "Git Commit: " << GP_GIT_COMMIT << std::endl;
    std::cout << "Compiler: MSVC " << _MSC_FULL_VER << std::endl;
    std::cout << "Architecture: " << GetTargetArch() << std::endl;

    // 验证 WIL RAII 句柄封装
    wil::unique_handle smokeEvent(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!smokeEvent.is_valid())
    {
        std::cerr << "WIL unique_handle creation failed: " << ::GetLastError() << std::endl;
        return 1;
    }
    std::cout << "WIL: OK" << std::endl;

    // 验证 Microsoft Detours 静态链接与事务接口（立即中止，不挂钩任何函数）
    const LONG beginErr = DetourTransactionBegin();
    if (beginErr != NO_ERROR)
    {
        std::cerr << "DetourTransactionBegin failed: " << beginErr << std::endl;
        return 1;
    }
    const LONG abortErr = DetourTransactionAbort();
    if (abortErr != NO_ERROR)
    {
        std::cerr << "DetourTransactionAbort failed: " << abortErr << std::endl;
        return 1;
    }
    std::cout << "Detours: OK" << std::endl;

    // 验证 C++/WinRT 运行时初始化与基础类型投影；
    // 内层作用域确保 WinRT 对象在 uninit_apartment() 前完成释放。
    try
    {
        winrt::init_apartment();
        {
            const winrt::Windows::Foundation::Uri uri(L"https://example.com");
            const std::string host = winrt::to_string(uri.Host());
            std::cout << "C++/WinRT Uri Host: " << host << std::endl;
        }
        winrt::uninit_apartment();
    }
    catch (const winrt::hresult_error& ex)
    {
        std::cerr << "C++/WinRT failed: " << winrt::to_string(ex.message()) << std::endl;
        return 1;
    }

    return 0;
}
