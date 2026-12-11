#include <gp/base/core/error.h>
#include <gp/base/ipc/security.h>
#include <gp/base/ipc/shared_memory.h>

#include <atomic>
#include <string>

namespace gp::base::ipc::detail
{

namespace
{

constexpr uint32_t kHeaderInitWaitLoops = 50U;

gp::Result<std::wstring> ValidateAndCopyName(std::wstring_view name) noexcept
{
    if (name.empty() || name.find(L'\0') != std::wstring_view::npos)
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        return gp::Ok(std::wstring(name));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

gp::Result<RawSharedSection> MapAndValidateExistingSection(wil::unique_handle mapping, size_t totalMappingBytes,
                                                           uint32_t magic, uint32_t version,
                                                           uint32_t expectedSize) noexcept
{
    // 传入字节数 0 映射已有节的完整范围，避免因旧版本节小于新版请求大小而直接报参数错误，从而统一走头部校验错误码
    void* rawView = ::MapViewOfFile(mapping.get(), FILE_MAP_READ | FILE_MAP_WRITE, 0U, 0U, 0U);
    if (rawView == nullptr)
    {
        return gp::Fail(gp::base::core::HResultFromLastError());
    }
    wil::unique_mapview_ptr<void> view(rawView);

    MEMORY_BASIC_INFORMATION regionInfo = {};
    if (::VirtualQuery(rawView, &regionInfo, sizeof(regionInfo)) == 0U || regionInfo.RegionSize < sizeof(SharedHeader))
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }

    auto* header = static_cast<SharedHeader*>(rawView);
    uint32_t actualSize = std::atomic_ref<uint32_t>(header->size).load(std::memory_order_acquire);

    // 兼容多进程/多线程并发执行 CreateOrOpen 时创建方刚分配完句柄、尚未完成头部 release 写入的极窄窗口
    for (uint32_t attempt = 0U; actualSize == 0U && attempt < kHeaderInitWaitLoops; ++attempt)
    {
        ::Sleep(1U);
        actualSize = std::atomic_ref<uint32_t>(header->size).load(std::memory_order_acquire);
    }

    if (header->magic != magic || header->version != version || actualSize != expectedSize ||
        regionInfo.RegionSize < totalMappingBytes)
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }

    RawSharedSection result;
    result.mapping = std::move(mapping);
    result.view = std::move(view);
    result.createdNew = false;
    return gp::Ok(std::move(result));
}

} // namespace

gp::Result<RawSharedSection> CreateOrOpenRawSection(std::wstring_view name, size_t totalMappingBytes, uint32_t magic,
                                                    uint32_t version, uint32_t expectedSize) noexcept
{
    if (totalMappingBytes < sizeof(SharedHeader) || expectedSize == 0U)
    {
        return gp::Fail(E_INVALIDARG);
    }

    auto nameRes = ValidateAndCopyName(name);
    GP_RETURN_IF_FAILED_RESULT(nameRes);

    auto sdRes = CreateCurrentUserOnlyDescriptor();
    GP_RETURN_IF_FAILED_RESULT(sdRes);

    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sdRes.Value().get();
    sa.bInheritHandle = FALSE;

    const uint64_t bytes64 = static_cast<uint64_t>(totalMappingBytes);
    const DWORD sizeHigh = static_cast<DWORD>(bytes64 >> 32U);
    const DWORD sizeLow = static_cast<DWORD>(bytes64 & 0xFFFFFFFFULL);
    const wchar_t* rawName = nameRes.Value().c_str();

    ::SetLastError(ERROR_SUCCESS);
    HANDLE rawMapping = ::CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, sizeHigh, sizeLow, rawName);
    const DWORD createErr = ::GetLastError();
    if (rawMapping == nullptr)
    {
        return gp::Fail(createErr != ERROR_SUCCESS ? HRESULT_FROM_WIN32(createErr) : E_FAIL);
    }

    wil::unique_handle mapping(rawMapping);
    if (createErr == ERROR_ALREADY_EXISTS)
    {
        return MapAndValidateExistingSection(std::move(mapping), totalMappingBytes, magic, version, expectedSize);
    }

    void* rawView = ::MapViewOfFile(mapping.get(), FILE_MAP_READ | FILE_MAP_WRITE, 0U, 0U, totalMappingBytes);
    if (rawView == nullptr)
    {
        return gp::Fail(gp::base::core::HResultFromLastError());
    }
    wil::unique_mapview_ptr<void> view(rawView);

    // 新页文件节已由内核清零；先写 magic/version/reserved，最后以 release 语义写入非零 size 作为初始化完成栅栏
    auto* header = static_cast<SharedHeader*>(rawView);
    header->magic = magic;
    header->version = version;
    header->reserved = 0U;
    std::atomic_ref<uint32_t>(header->size).store(expectedSize, std::memory_order_release);

    RawSharedSection result;
    result.mapping = std::move(mapping);
    result.view = std::move(view);
    result.createdNew = true;
    return gp::Ok(std::move(result));
}

gp::Result<RawSharedSection> OpenExistingRawSection(std::wstring_view name, size_t totalMappingBytes, uint32_t magic,
                                                    uint32_t version, uint32_t expectedSize) noexcept
{
    if (totalMappingBytes < sizeof(SharedHeader) || expectedSize == 0U)
    {
        return gp::Fail(E_INVALIDARG);
    }

    auto nameRes = ValidateAndCopyName(name);
    GP_RETURN_IF_FAILED_RESULT(nameRes);

    HANDLE rawMapping = ::OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, nameRes.Value().c_str());
    if (rawMapping == nullptr)
    {
        return gp::Fail(gp::base::core::HResultFromLastError());
    }

    wil::unique_handle mapping(rawMapping);
    return MapAndValidateExistingSection(std::move(mapping), totalMappingBytes, magic, version, expectedSize);
}

} // namespace gp::base::ipc::detail
