#include <gp/base/core/error.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/log/log.h>
#include <gp/services/symbol_resolver/pdb_downloader.h>
#include <gp/services/symbol_resolver/pdb_parser.h>

#include <wil/resource.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <dbghelp.h>
#include <mutex>
#include <set>
#include <string>
#include <utility>

namespace gp::services::symbol_resolver
{
namespace
{

constexpr DWORD kCommonSymOptions = SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS;
constexpr DWORD kUndecoratedSymOptions = kCommonSymOptions | SYMOPT_UNDNAME;
constexpr DWORD kDecoratedPublicSymOptions = kCommonSymOptions | SYMOPT_PUBLICS_ONLY;
constexpr size_t kMaxSymbolNameChars = MAX_SYM_NAME;
constexpr size_t kHeaderProbeBytes = 32U;

std::mutex& GetDbghelpMutex() noexcept
{
    static std::mutex s_dbghelpMutex;
    return s_dbghelpMutex;
}

HANDLE AllocatePseudoProcessHandle() noexcept
{
    static std::atomic<uintptr_t> s_nextHandle{0x47500000U};
    const uintptr_t raw = s_nextHandle.fetch_add(0x10U, std::memory_order_relaxed);
    return reinterpret_cast<HANDLE>(raw);
}

HRESULT ValidateLocalPdbFile(const std::wstring& pdbPath) noexcept
{
    wil::unique_hfile file(::CreateFileW(pdbPath.c_str(), GENERIC_READ,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
    {
        return base::core::HResultFromLastError();
    }

    std::array<std::byte, kHeaderProbeBytes> header{};
    DWORD bytesRead = 0U;
    if (::ReadFile(file.get(), header.data(), static_cast<DWORD>(header.size()), &bytesRead, nullptr) == FALSE)
    {
        return base::core::HResultFromLastError();
    }
    if (!IsValidPdbHeader(std::span<const std::byte>(header.data(), bytesRead)))
    {
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    return S_OK;
}

struct DbghelpSession
{
    HANDLE processHandle = nullptr;
    bool initialized = false;
    bool moduleLoaded = false;

    HRESULT EnsureLoadedLocked(const std::wstring& pdbPath, uint32_t sizeOfImage, DWORD symOptions) noexcept
    {
        ::SymSetOptions(symOptions);
        if (moduleLoaded)
        {
            return S_OK;
        }

        processHandle = AllocatePseudoProcessHandle();
        if (::SymInitializeW(processHandle, nullptr, FALSE) == FALSE)
        {
            const HRESULT hr = base::core::HResultFromLastError();
            processHandle = nullptr;
            return hr;
        }
        initialized = true;

        ::SetLastError(ERROR_SUCCESS);
        const DWORD64 loadedBase = ::SymLoadModuleExW(processHandle, nullptr, pdbPath.c_str(), nullptr,
                                                      kPdbFakeBaseAddress, sizeOfImage, nullptr, 0U);
        if (loadedBase == 0ULL && ::GetLastError() != ERROR_SUCCESS)
        {
            const HRESULT hr = base::core::HResultFromLastError();
            (void)::SymCleanup(processHandle);
            processHandle = nullptr;
            initialized = false;
            return hr;
        }

        moduleLoaded = true;
        return S_OK;
    }

    void CloseLocked() noexcept
    {
        if (moduleLoaded && processHandle != nullptr)
        {
            (void)::SymUnloadModule64(processHandle, kPdbFakeBaseAddress);
            moduleLoaded = false;
        }
        if (initialized && processHandle != nullptr)
        {
            (void)::SymCleanup(processHandle);
            initialized = false;
        }
        processHandle = nullptr;
    }
};

struct DecoratedEnumContext
{
    std::wstring_view targetName;
    uint64_t matchedAddress = 0ULL;
    bool found = false;
};

std::wstring_view ExtractSymbolNameView(const SYMBOL_INFOW& symInfo) noexcept
{
    if (symInfo.NameLen == 0U)
    {
        return std::wstring_view(symInfo.Name);
    }

    // SymEnumSymbolsW 在部分 Windows 版本的 dbghelp.dll 中会将末尾 L'\0' 计入 NameLen，此处统一剥离
    std::wstring_view view(symInfo.Name, symInfo.NameLen);
    while (!view.empty() && view.back() == L'\0')
    {
        view.remove_suffix(1U);
    }
    return view;
}

BOOL CALLBACK EnumDecoratedSymbolsCallback(PSYMBOL_INFOW symInfo, ULONG, PVOID userContext) noexcept
{
    auto* ctx = static_cast<DecoratedEnumContext*>(userContext);
    if (ctx == nullptr || symInfo == nullptr)
    {
        return TRUE;
    }

    const std::wstring_view currentName = ExtractSymbolNameView(*symInfo);
    if (!currentName.empty() && currentName == ctx->targetName)
    {
        ctx->matchedAddress = symInfo->Address;
        ctx->found = true;
        return FALSE;
    }
    return TRUE;
}

struct SymbolList
{
    uint32_t imageSize = 0U;
    HRESULT error = S_OK;
    std::set<std::pair<uint32_t, std::wstring>> names;
};

BOOL CALLBACK CollectSymbols(PSYMBOL_INFOW info, ULONG, PVOID context) noexcept
{
    auto& list = *static_cast<SymbolList*>(context);
    if (!info || info->Address < kPdbFakeBaseAddress || info->Address - kPdbFakeBaseAddress >= list.imageSize)
    {
        return TRUE;
    }
    const auto name = ExtractSymbolNameView(*info);
    if (!name.empty())
    {
        try
        {
            list.names.emplace(static_cast<uint32_t>(info->Address - kPdbFakeBaseAddress), name);
        }
        catch (...)
        {
            list.error = E_OUTOFMEMORY;
            return FALSE;
        }
    }
    return TRUE;
}

HRESULT CollectSessionLocked(DbghelpSession& session, const std::wstring& path, DWORD options, SymbolList& list)
{
    const HRESULT hr = session.EnsureLoadedLocked(path, list.imageSize, options);
    if (FAILED(hr))
    {
        return hr;
    }
    ::SetLastError(ERROR_SUCCESS);
    if (!::SymEnumSymbolsW(session.processHandle, kPdbFakeBaseAddress, L"*", &CollectSymbols, &list))
    {
        return FAILED(list.error) ? list.error : base::core::HResultFromLastError();
    }
    return list.error;
}

} // namespace

struct PdbParser::Impl
{
    std::wstring pdbPath;
    uint32_t sizeOfImage = 0U;
    bool isOpen = false;
    mutable DbghelpSession undecoratedSession;
    mutable DbghelpSession decoratedPublicSession;

    ~Impl() noexcept
    {
        Close();
    }

    void Close() noexcept
    {
        if (!isOpen && !undecoratedSession.initialized && !decoratedPublicSession.initialized)
        {
            return;
        }
        const std::lock_guard lock(GetDbghelpMutex());
        decoratedPublicSession.CloseLocked();
        undecoratedSession.CloseLocked();
        pdbPath.clear();
        sizeOfImage = 0U;
        isOpen = false;
    }
};

PdbParser::PdbParser() noexcept = default;
PdbParser::PdbParser(PdbParser&&) noexcept = default;
PdbParser& PdbParser::operator=(PdbParser&&) noexcept = default;
PdbParser::~PdbParser() noexcept = default;

HRESULT PdbParser::Open(std::wstring_view pdbPath, const base::pe::ModuleIdentity& identity) noexcept
{
    Close();

    if (pdbPath.empty() || pdbPath.find(L'\0') != std::wstring_view::npos || identity.sizeOfImage == 0U)
    {
        return E_INVALIDARG;
    }

    std::unique_ptr<Impl> nextImpl;
    try
    {
        nextImpl = std::make_unique<Impl>();
        nextImpl->pdbPath.assign(pdbPath);
        nextImpl->sizeOfImage = identity.sizeOfImage;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    const HRESULT fileHr = ValidateLocalPdbFile(nextImpl->pdbPath);
    if (FAILED(fileHr))
    {
        return fileHr;
    }

    {
        const std::lock_guard lock(GetDbghelpMutex());
        auto& session = nextImpl->undecoratedSession;
        const HRESULT loadHr =
            session.EnsureLoadedLocked(nextImpl->pdbPath, nextImpl->sizeOfImage, kUndecoratedSymOptions);
        if (FAILED(loadHr))
        {
            GP_LOG_WARN("symbol_resolver", "SymLoadModuleExW failed for '{}': hr=0x{:08X}", nextImpl->pdbPath,
                        static_cast<uint32_t>(loadHr));
            return loadHr;
        }
    }

    nextImpl->isOpen = true;
    m_impl = std::move(nextImpl);
    return S_OK;
}

void PdbParser::Close() noexcept
{
    if (m_impl)
    {
        m_impl->Close();
        m_impl.reset();
    }
}

bool PdbParser::IsOpen() const noexcept
{
    return m_impl != nullptr && m_impl->isOpen;
}

gp::Result<uint32_t> PdbParser::FindRva(std::string_view symbol, bool decorated) const noexcept
{
    if (!IsOpen())
    {
        return gp::Fail(E_HANDLE);
    }
    if (symbol.empty() || symbol.find('\0') != std::string_view::npos || symbol.size() > kMaxSymbolNameChars)
    {
        return gp::Fail(E_INVALIDARG);
    }

    const std::wstring wideSymbol = base::core::Utf8ToWide(symbol);
    if (wideSymbol.empty() || wideSymbol.size() > kMaxSymbolNameChars)
    {
        return gp::Fail(E_INVALIDARG);
    }

    uint64_t symbolAddress = 0ULL;
    {
        const std::lock_guard lock(GetDbghelpMutex());
        if (decorated)
        {
            const HRESULT loadHr = m_impl->decoratedPublicSession.EnsureLoadedLocked(
                m_impl->pdbPath, m_impl->sizeOfImage, kDecoratedPublicSymOptions);
            if (FAILED(loadHr))
            {
                return gp::Fail(loadHr);
            }

            DecoratedEnumContext enumCtx{};
            enumCtx.targetName = wideSymbol;
            // 回调命中并主动返回 FALSE 提前结束遍历时，SymEnumSymbolsW 亦返回 FALSE，故以 enumCtx.found 为准
            (void)::SymEnumSymbolsW(m_impl->decoratedPublicSession.processHandle, kPdbFakeBaseAddress, L"*",
                                    &EnumDecoratedSymbolsCallback, &enumCtx);
            if (!enumCtx.found)
            {
                return gp::Fail(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
            }
            symbolAddress = enumCtx.matchedAddress;
        }
        else
        {
            const HRESULT loadHr = m_impl->undecoratedSession.EnsureLoadedLocked(m_impl->pdbPath, m_impl->sizeOfImage,
                                                                                 kUndecoratedSymOptions);
            if (FAILED(loadHr))
            {
                return gp::Fail(loadHr);
            }

            constexpr size_t kSymBufferBytes = sizeof(SYMBOL_INFOW) + (kMaxSymbolNameChars * sizeof(wchar_t));
            alignas(SYMBOL_INFOW) std::array<std::byte, kSymBufferBytes> rawBuffer{};
            auto* symInfo = reinterpret_cast<SYMBOL_INFOW*>(rawBuffer.data());
            symInfo->SizeOfStruct = sizeof(SYMBOL_INFOW);
            symInfo->MaxNameLen = static_cast<ULONG>(kMaxSymbolNameChars);

            if (::SymFromNameW(m_impl->undecoratedSession.processHandle, wideSymbol.c_str(), symInfo) == FALSE)
            {
                return gp::Fail(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
            }

            if (ExtractSymbolNameView(*symInfo) != wideSymbol)
            {
                return gp::Fail(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
            }
            symbolAddress = symInfo->Address;
        }
    }

    if (symbolAddress < kPdbFakeBaseAddress)
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }

    const uint64_t rva64 = symbolAddress - kPdbFakeBaseAddress;
    if (rva64 >= static_cast<uint64_t>(m_impl->sizeOfImage))
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }

    return gp::Ok(static_cast<uint32_t>(rva64));
}

gp::Result<std::vector<PdbSymbol>> PdbParser::EnumerateSymbols(std::string_view filter) const noexcept
{
    if (!IsOpen())
    {
        return gp::Fail(E_HANDLE);
    }
    const auto keyword = base::core::Utf8ToWide(filter);
    if ((!filter.empty() && keyword.empty()) || filter.find('\0') != std::string_view::npos)
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        // 仅查公共表会漏掉文件内 static 函数，仅查完整调试信息又可能丢失修饰名。
        SymbolList publics;
        SymbolList globals;
        publics.imageSize = globals.imageSize = m_impl->sizeOfImage;
        std::vector<PdbSymbol> matches;
        const auto append = [&](uint32_t rva, std::wstring_view raw, std::wstring_view plain) {
            if (raw.find(keyword) != std::wstring_view::npos || plain.find(keyword) != std::wstring_view::npos)
            {
                matches.push_back({base::core::WideToUtf8(raw), base::core::WideToUtf8(plain), rva});
            }
        };
        {
            const std::lock_guard lock(GetDbghelpMutex());
            HRESULT hr = CollectSessionLocked(m_impl->decoratedPublicSession, m_impl->pdbPath,
                                              kDecoratedPublicSymOptions, publics);
            if (FAILED(hr))
            {
                return gp::Fail(hr);
            }
            hr = CollectSessionLocked(m_impl->undecoratedSession, m_impl->pdbPath, kUndecoratedSymOptions, globals);
            if (FAILED(hr))
            {
                return gp::Fail(hr);
            }

            // 回调结束后再调用 dbghelp 解名，避免重入。按地址和名称同时去重，保留同址别名。
            std::array<wchar_t, kMaxSymbolNameChars> buffer{};
            for (const auto& [rva, raw] : publics.names)
            {
                std::wstring_view plain = raw;
                if (raw.front() == L'?' &&
                    ::UnDecorateSymbolNameW(raw.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()),
                                            UNDNAME_NAME_ONLY) != 0U)
                {
                    plain = buffer.data();
                }
                append(rva, raw, plain);
                globals.names.erase({rva, raw});
                if (plain != raw)
                {
                    globals.names.erase({rva, std::wstring(plain)});
                }
            }
        }
        for (const auto& [rva, name] : globals.names)
        {
            append(rva, name, name);
        }
        return gp::Ok(std::move(matches));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

} // namespace gp::services::symbol_resolver
