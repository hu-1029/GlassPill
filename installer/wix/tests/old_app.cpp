#include <gp/base/core/win32.h>
#include <gp/contracts/ids/ids.h>

#include <string_view>

// 只在一次性构建机上模拟旧版的窗口协议，不连接桌面引擎。
namespace
{
UINT quitMessage = 0;

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM param, LPARAM data)
{
    if ((quitMessage && message == quitMessage && param == 1) || (!quitMessage && message == WM_CLOSE))
    {
        ::PostQuitMessage(0);
        return 0;
    }
    return ::DefWindowProcW(window, message, param, data);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR args, int)
{
    namespace ids = gp::contracts::ids;
    const bool host = std::wstring_view(args) == L"/host";
    if (!host && std::wstring_view(args) != L"/settings")
    {
        return 0;
    }
    quitMessage = host ? ::RegisterWindowMessageW(ids::kHostCommandMessage) : 0;
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = WindowProc;
    wc.lpszClassName = host ? ids::kHostWindowClass : ids::kSettingsWindowClass;
    if (!::RegisterClassW(&wc) || !::CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0,
                                                     host ? HWND_MESSAGE : nullptr, nullptr, instance, nullptr))
    {
        return 1;
    }
    MSG msg{};
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        ::DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}
