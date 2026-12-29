#include <gp/base/core/scope.h>
#include <gp/base/os/os_info.h>
#include <gp/base/os/paths.h>
#include <gp/services/catalog/catalog.h>

#include <wil/com.h>
#include <wil/resource.h>
#include <wil/result.h>

#include <appmodel.h>
#include <array>
#include <propkey.h>
#include <shellapi.h>
#include <shlguid.h>

namespace gp::services::catalog
{
namespace
{
using namespace ipc;
using Item = wil::com_ptr_nothrow<IShellItem>;
using Origin = CatalogOrigin;

HRESULT FileIdentity(const std::wstring& path, std::wstring& identity)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return HRESULT_FROM_WIN32(GetLastError());
    if (attributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS))
        return HRESULT_FROM_WIN32(ERROR_FILE_OFFLINE);
    // 只读取元数据，不跟随重解析点或唤醒云端内容。硬链接仍按桌面条目区分。
    wil::unique_hfile handle(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                         FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!handle)
        return HRESULT_FROM_WIN32(GetLastError());
    BY_HANDLE_FILE_INFORMATION info{};
    RETURN_IF_WIN32_BOOL_FALSE(GetFileInformationByHandle(handle.get(), &info));
    identity = std::to_wstring(info.dwVolumeSerialNumber) + L":" + std::to_wstring(info.nFileIndexHigh) + L":" +
               std::to_wstring(info.nFileIndexLow);
    if ((info.nNumberOfLinks > 1 && !(attributes & FILE_ATTRIBUTE_DIRECTORY)) ||
        (!info.nFileIndexHigh && !info.nFileIndexLow))
        identity += path;
    return S_OK;
}

HRESULT CheckLink(IShellItem* item, const std::wstring& path)
{
    if (path.size() < 4 || _wcsicmp(path.c_str() + path.size() - 4, L".lnk") != 0)
        return S_OK;
    wil::com_ptr_nothrow<IShellLinkW> link;
    RETURN_IF_FAILED(item->BindToHandler(nullptr, BHID_SFUIObject, IID_PPV_ARGS(link.put())));
    std::array<wchar_t, MAX_PATH> target{};
    const auto hr = link->GetPath(target.data(), static_cast<int>(target.size()), nullptr, SLGP_RAWPATH);
    RETURN_IF_FAILED(hr);
    // 无文件路径的 Shell 快捷方式交由系统处理。这里不调用可能搜索、修复或弹窗的 Resolve。
    if (hr == S_FALSE || !target[0])
        return S_OK;
    std::array<wchar_t, 32768> expanded{};
    const auto length = ExpandEnvironmentStringsW(target.data(), expanded.data(), static_cast<DWORD>(expanded.size()));
    if (!length || length > expanded.size())
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    const auto attributes = GetFileAttributesW(expanded.data());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return HRESULT_FROM_WIN32(GetLastError());
    return attributes & FILE_ATTRIBUTE_OFFLINE ? HRESULT_FROM_WIN32(ERROR_FILE_OFFLINE) : S_OK;
}

bool Packaged(IShellItem* item)
{
    wil::com_ptr_nothrow<IShellItem2> properties;
    wil::unique_cotaskmem_string id;
    if (FAILED(item->QueryInterface(IID_PPV_ARGS(properties.put()))) ||
        FAILED(properties->GetString(PKEY_AppUserModel_ID, id.put())) || !id)
        return false;
    UINT32 family = 0, app = 0;
    return ParseApplicationUserModelId(id.get(), &family, nullptr, &app, nullptr) == ERROR_INSUFFICIENT_BUFFER;
}

HRESULT Collect(IShellItem* folder, Origin origin, std::stop_token stop, std::vector<SourceItem>& items)
{
    wil::com_ptr_nothrow<IEnumShellItems> list;
    RETURN_IF_FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(list.put())));
    while (!stop.stop_requested())
    {
        Item entry;
        ULONG count = 0;
        const auto hr = list->Next(1, entry.put(), &count);
        if (hr == S_FALSE)
            return S_OK;
        RETURN_IF_FAILED(hr);
        if (!entry || count != 1)
            return E_UNEXPECTED;
        const bool file = origin == Origin::Personal || origin == Origin::PublicDesktop;
        if (origin == Origin::Virtual)
        {
            SFGAOF mask = 0;
            if (FAILED(entry->GetAttributes(SFGAO_FILESYSTEM, &mask)) || (mask & SFGAO_FILESYSTEM))
                continue;
        }
        wil::unique_cotaskmem_string name, path;
        if (FAILED(entry->GetDisplayName(SIGDN_NORMALDISPLAY, name.put())) || !name ||
            FAILED(entry->GetDisplayName(file ? SIGDN_FILESYSPATH : SIGDN_DESKTOPABSOLUTEPARSING, path.put())) || !path)
            continue;
        SourceItem item;
        item.displayName = name.get();
        if (item.displayName.empty() || item.displayName.find_first_of(L"\\/") != std::wstring::npos)
            continue;
        item.origin = origin == Origin::Application && Packaged(entry.get()) ? Origin::Packaged : origin;
        item.locator = path.get();
        item.identity = item.locator;
        if (file)
        {
            item.availability = FileIdentity(item.locator, item.identity);
            if (item.availability == S_OK)
                item.availability = CheckLink(entry.get(), item.locator);
        }
        // 复制 Shell 自身生成的绝对 PIDL，避免用名称猜测打包应用或虚拟项的执行路径。
        PIDLIST_ABSOLUTE pidl = nullptr;
        RETURN_IF_FAILED(SHGetIDListFromObject(entry.get(), &pidl));
        const auto freeId = base::core::MakeScopeExit([&]() noexcept { CoTaskMemFree(pidl); });
        const auto begin = reinterpret_cast<const uint8_t*>(pidl);
        item.nativeId.assign(begin, begin + ILGetSize(pidl));
        items.push_back(std::move(item));
    }
    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
}

class NativeSource final : public Source
{
  public:
    NativeSource(HWND owner, UINT first) : m_owner(owner), m_first(first) {}
    ~NativeSource() override
    {
        Unsubscribe();
    }

    HRESULT Subscribe(uint64_t capabilities) noexcept override
    {
        if (m_count)
            return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        if (capabilities & Applications)
        {
            RETURN_IF_FAILED(Watch(FOLDERID_AppsFolder, m_first, false));
            RETURN_IF_FAILED(Watch(FOLDERID_Programs, m_first, true));
            RETURN_IF_FAILED(Watch(FOLDERID_CommonPrograms, m_first, true));
        }
        if (capabilities & Desktop)
        {
            RETURN_IF_FAILED(Watch(FOLDERID_Desktop, m_first + 1, false));
            RETURN_IF_FAILED(Watch(FOLDERID_PublicDesktop, m_first + 1, false));
        }
        return S_OK;
    }

    void Unsubscribe() noexcept override
    {
        while (m_count)
            LOG_IF_WIN32_BOOL_FALSE(SHChangeNotifyDeregister(m_registrations[--m_count]));
    }

    HRESULT Enumerate(CatalogKind kind, std::stop_token stop, std::vector<SourceItem>& items) noexcept override
    try
    {
        RETURN_IF_FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const auto finish = base::core::MakeScopeExit([]() noexcept { CoUninitialize(); });
        Item folder;
        if (kind == CatalogKind::Applications)
        {
            RETURN_IF_FAILED(
                SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(folder.put())));
            return Collect(folder.get(), Origin::Application, stop, items);
        }
        for (auto origin : {Origin::Personal, Origin::PublicDesktop})
        {
            const auto path =
                base::os::GetKnownFolder(origin == Origin::Personal ? FOLDERID_Desktop : FOLDERID_PublicDesktop);
            if (!path)
                return path.Error();
            RETURN_IF_FAILED(SHCreateItemFromParsingName(path.Value().c_str(), nullptr, IID_PPV_ARGS(folder.put())));
            RETURN_IF_FAILED(Collect(folder.get(), origin, stop, items));
        }
        ITEMIDLIST root{};
        RETURN_IF_FAILED(SHCreateItemFromIDList(&root, IID_PPV_ARGS(folder.put())));
        return Collect(folder.get(), Origin::Virtual, stop, items);
    }
    CATCH_RETURN()

    HRESULT Decode(const SourceItem& item, uint32_t pixels, CatalogIcon& image) noexcept override
    try
    {
        RETURN_IF_FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
        const auto finish = base::core::MakeScopeExit([]() noexcept { CoUninitialize(); });
        wil::com_ptr_nothrow<IShellItemImageFactory> factory;
        RETURN_IF_FAILED(SHCreateItemFromIDList(reinterpret_cast<PCIDLIST_ABSOLUTE>(item.nativeId.data()),
                                                IID_PPV_ARGS(factory.put())));
        const auto edge = static_cast<LONG>(pixels);
        HBITMAP bitmap = nullptr;
        RETURN_IF_FAILED(factory->GetImage({edge, edge}, SIIGBF_ICONONLY, &bitmap));
        const auto release = base::core::MakeScopeExit([&]() noexcept { DeleteObject(bitmap); });
        BITMAP info{};
        if (!GetObjectW(bitmap, sizeof(info), &info) || info.bmWidth <= 0 || info.bmHeight <= 0 ||
            info.bmWidth > edge || info.bmHeight > edge)
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        BITMAPINFO dib{};
        dib.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        dib.bmiHeader.biWidth = info.bmWidth;
        dib.bmiHeader.biHeight = -info.bmHeight;
        dib.bmiHeader.biPlanes = 1;
        dib.bmiHeader.biBitCount = 32;
        image.width = static_cast<uint32_t>(info.bmWidth);
        image.height = static_cast<uint32_t>(info.bmHeight);
        image.bgra.resize(image.width * image.height * 4U);
        const auto dc = CreateCompatibleDC(nullptr);
        if (!dc)
            return E_FAIL;
        const auto deleteDc = base::core::MakeScopeExit([&]() noexcept { DeleteDC(dc); });
        return GetDIBits(dc, bitmap, 0, image.height, image.bgra.data(), &dib, DIB_RGB_COLORS) == info.bmHeight
                   ? S_OK
                   : E_FAIL;
    }
    CATCH_RETURN()

    HRESULT Open(const SourceItem& item) noexcept override
    try
    {
        Item target;
        const auto pidl = reinterpret_cast<PCIDLIST_ABSOLUTE>(item.nativeId.data());
        RETURN_IF_FAILED(SHCreateItemFromIDList(pidl, IID_PPV_ARGS(target.put())));
        if (item.origin == Origin::Personal || item.origin == Origin::PublicDesktop)
        {
            std::wstring identity;
            RETURN_IF_FAILED(FileIdentity(item.locator, identity));
            if (identity != item.identity)
                return kStaleCatalog;
            RETURN_IF_FAILED(CheckLink(target.get(), item.locator));
        }
        SHELLEXECUTEINFOW open{};
        open.cbSize = sizeof(open);
        open.hwnd = m_owner;
        open.fMask = SEE_MASK_INVOKEIDLIST;
        open.lpIDList = const_cast<ITEMIDLIST*>(pidl);
        open.nShow = SW_SHOWNORMAL;
        RETURN_IF_WIN32_BOOL_FALSE(ShellExecuteExW(&open));
        return S_OK;
    }
    CATCH_RETURN()

  private:
    HRESULT Watch(REFKNOWNFOLDERID folder, UINT message, bool recursive) noexcept
    {
        PIDLIST_ABSOLUTE pidl = nullptr;
        RETURN_IF_FAILED(SHGetKnownFolderIDList(folder, KF_FLAG_DEFAULT, nullptr, &pidl));
        const auto freeId = base::core::MakeScopeExit([&]() noexcept { CoTaskMemFree(pidl); });
        const SHChangeNotifyEntry entry{pidl, recursive ? TRUE : FALSE};
        const int flags = SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery |
                          (recursive ? SHCNRF_RecursiveInterrupt : 0);
        const auto id = SHChangeNotifyRegister(
            m_owner, flags, SHCNE_DISKEVENTS | SHCNE_ASSOCCHANGED | SHCNE_DRIVEADD | SHCNE_DRIVEREMOVED, message, 1,
            &entry);
        if (!id)
            return E_FAIL;
        m_registrations[m_count++] = id;
        return S_OK;
    }
    HWND m_owner;
    UINT m_first;
    std::array<ULONG, 5> m_registrations{};
    size_t m_count = 0;
};
} // namespace

gp::Result<std::unique_ptr<Catalog>> StartShell(HWND owner, UINT firstMessage, Options options,
                                                std::span<const settings::CapabilityProbe> probes) noexcept
try
{
    DWORD process = 0;
    if (!GetWindowThreadProcessId(owner, &process) || process != GetCurrentProcessId() || firstMessage < WM_APP ||
        firstMessage >= 0xbfff)
        return gp::Fail(E_INVALIDARG);
    const auto& target = options.target;
    const auto os = base::os::QueryOsInfo();
    if (!os)
        return gp::Fail(os.Error());
    if (os.Value().isServer || os.Value().build < 22621)
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    if (os.Value().build != target.build || os.Value().ubr != target.buildRevision ||
        os.Value().nativeMachine != target.architecture)
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_RETRY));
    return Catalog::Start(std::make_unique<NativeSource>(owner, firstMessage), std::move(options), probes);
}
catch (...)
{
    return gp::Fail(wil::ResultFromCaughtException());
}

HRESULT ShellChanged(Catalog& catalog, UINT firstMessage, UINT message, WPARAM change, LPARAM process) noexcept
{
    if (message != firstMessage && message != firstMessage + 1)
        return E_INVALIDARG;
    const auto handle =
        SHChangeNotification_Lock(reinterpret_cast<HANDLE>(change), static_cast<DWORD>(process), nullptr, nullptr);
    if (!handle)
        return E_FAIL;
    RETURN_IF_WIN32_BOOL_FALSE(SHChangeNotification_Unlock(handle));
    return catalog.Refresh(message == firstMessage ? CatalogKind::Applications : CatalogKind::Desktop);
}
} // namespace gp::services::catalog
