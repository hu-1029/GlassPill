#include <gp/base/core/strings.h>
#include <gp/base/pe/module_identity.h>

#include <format>
#include <utility>

namespace gp::base::pe
{

namespace
{

std::wstring FormatPdbSignatureWide(const GUID& guid, uint32_t age)
{
    return std::format(L"{:08X}{:04X}{:04X}{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}{:X}", guid.Data1,
                       guid.Data2, guid.Data3, guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
                       guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7], age);
}

std::wstring_view ExtractBaseFileNameWide(std::wstring_view pathOrName) noexcept
{
    const size_t sepPos = pathOrName.find_last_of(L"\\/");
    return (sepPos == std::wstring_view::npos) ? pathOrName : pathOrName.substr(sepPos + 1U);
}

std::string_view ExtractBaseFileNameUtf8(std::string_view pathOrName) noexcept
{
    const size_t sepPos = pathOrName.find_last_of("\\/");
    return (sepPos == std::string_view::npos) ? pathOrName : pathOrName.substr(sepPos + 1U);
}

} // namespace

std::wstring ModuleIdentity::ToCacheKey() const noexcept
{
    try
    {
        const std::wstring sig = FormatPdbSignatureWide(pdbGuid, pdbAge);
        return std::format(L"{}|{:04X}|{:08X}|{:08X}|{}", fileName, machine, timeDateStamp, sizeOfImage, sig);
    }
    catch (...)
    {
        return {};
    }
}

std::wstring ModuleIdentity::ToSymbolServerPath() const noexcept
{
    const std::string_view cleanPdbUtf8 = ExtractBaseFileNameUtf8(pdbName);
    if (cleanPdbUtf8.empty())
    {
        return {};
    }

    const std::wstring widePdb = gp::base::core::Utf8ToWide(cleanPdbUtf8);
    if (widePdb.empty())
    {
        return {};
    }

    try
    {
        const std::wstring sig = FormatPdbSignatureWide(pdbGuid, pdbAge);
        return std::format(L"{}/{}/{}", widePdb, sig, widePdb);
    }
    catch (...)
    {
        return {};
    }
}

gp::Result<ModuleIdentity> ComputeIdentity(const PeImage& image, std::wstring_view fileName) noexcept
{
    if (!image.IsValid())
    {
        return gp::Fail(E_INVALIDARG);
    }

    const std::wstring_view baseName = gp::base::core::Trim(ExtractBaseFileNameWide(fileName));
    if (baseName.empty() || baseName.find(L'\0') != std::wstring_view::npos)
    {
        return gp::Fail(E_INVALIDARG);
    }

    std::wstring lowerName = gp::base::core::ToLower(baseName);
    if (lowerName.empty())
    {
        return gp::Fail(E_OUTOFMEMORY);
    }

    try
    {
        ModuleIdentity identity;
        identity.fileName = std::move(lowerName);
        identity.machine = image.Machine();
        identity.timeDateStamp = image.TimeDateStamp();
        identity.sizeOfImage = image.SizeOfImage();

        if (auto cv = image.CodeView(); cv.has_value())
        {
            identity.pdbName = std::move(cv->pdbName);
            identity.pdbGuid = cv->guid;
            identity.pdbAge = cv->age;
        }

        return gp::Ok(std::move(identity));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

} // namespace gp::base::pe
