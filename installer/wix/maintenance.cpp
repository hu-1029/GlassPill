#include <gp/base/core/win32.h>

#include <iterator>
#include <msiquery.h>
#include <string_view>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{
struct Options
{
    MSIHANDLE install;
    bool remove;
    bool checked;
};

bool Read(MSIHANDLE install, const wchar_t* key, wchar_t (&value)[512]) noexcept
{
    DWORD size = static_cast<DWORD>(std::size(value));
    return ::MsiGetPropertyW(install, key, value, &size) == ERROR_SUCCESS && size != 0;
}

INT_PTR CALLBACK Dialog(HWND window, UINT message, WPARAM wParam, LPARAM lParam) noexcept
{
    if (message == WM_INITDIALOG)
    {
        const auto& options = *reinterpret_cast<Options*>(lParam);
        const auto label = [&](int id, const wchar_t* key) {
            wchar_t value[512]{};
            return Read(options.install, key, value) && ::SetDlgItemTextW(window, id, value);
        };
        if (!label(102, options.remove ? L"GpRemoveText" : L"GpUpgradeText") ||
            !label(103, options.remove ? L"GpPurgeLabel" : L"GpRestartLabel") || !label(IDOK, L"GpContinueLabel") ||
            !label(IDCANCEL, L"GpCancelLabel"))
        {
            ::EndDialog(window, IDCANCEL);
        }
        ::CheckDlgButton(window, 103, options.checked ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    }
    if (message == WM_COMMAND && LOWORD(wParam) == IDOK)
    {
        ::EndDialog(window, ::IsDlgButtonChecked(window, 103) == BST_CHECKED ? IDYES : IDNO);
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wParam) == IDCANCEL))
    {
        ::EndDialog(window, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}
} // namespace

// 只在 MSI 完整交互序列中运行。选择结果经安全属性传入执行序列，取消发生在停用旧版之前。
extern "C" __declspec(dllexport) UINT __stdcall ChooseMaintenance(MSIHANDLE install) noexcept
{
    wchar_t value[512]{};
    const bool remove = Read(install, L"Installed", value);
    const auto key = remove ? L"PURGE_USER_DATA" : L"RESTART_EXPLORER";
    Options options{install, remove, Read(install, key, value) && std::wstring_view(value) == L"1"};
    const auto clicked = ::DialogBoxParamW(reinterpret_cast<HINSTANCE>(&__ImageBase), MAKEINTRESOURCEW(101), nullptr,
                                           Dialog, reinterpret_cast<LPARAM>(&options));
    if (clicked != IDYES && clicked != IDNO)
    {
        return ERROR_INSTALL_USEREXIT;
    }
    return ::MsiSetPropertyW(install, key, clicked == IDYES ? L"1" : L"0");
}
