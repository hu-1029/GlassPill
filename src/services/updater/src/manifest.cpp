#include <gp/base/core/strings.h>
#include <gp/services/updater/manifest.h>

#include "internal.h"

#include <charconv>
#include <limits>
#include <nlohmann/json.hpp>
#include <set>
#include <vector>

namespace gp::services::updater
{
namespace
{
using Json = nlohmann::json;

struct InvalidManifest
{
};

void Require(bool valid)
{
    if (!valid)
        throw InvalidManifest{};
}

const std::string& Text(const Json& object, const char* key)
{
    const auto& value = object.at(key).get_ref<const std::string&>();
    Require(value.find('\0') == std::string::npos);
    return value;
}

uint64_t Number(const Json& object, const char* key)
{
    const auto& value = object.at(key);
    Require(value.is_number_unsigned());
    return value.get<uint64_t>();
}

FileVersion ParseVersion(std::string_view text)
{
    FileVersion version;
    for (auto* component : {&version.major, &version.minor, &version.build, &version.revision})
    {
        const auto* end = text.data() + text.size();
        const auto [next, error] = std::from_chars(text.data(), end, *component);
        Require(error == std::errc{});
        if (component == &version.revision)
        {
            Require(next == end);
            break;
        }
        Require(next != end && *next == '.');
        text.remove_prefix(static_cast<size_t>(next - text.data()) + 1);
    }
    return version;
}

std::optional<UpdatePackage> ParsePackage(const Json& packages, const char* arch)
{
    if (!packages.contains(arch))
        return std::nullopt;

    const auto& entry = packages.at(arch);
    UpdatePackage package{base::core::Utf8ToWide(Text(entry, "url")), Text(entry, "sha256"), Number(entry, "sizeBytes"),
                          entry.at("mandatory").get<bool>()};
    Require(detail::IsValidPackage(package));
    return package;
}
} // namespace

const UpdatePackage* UpdateManifest::PackageFor(USHORT nativeMachine) const noexcept
{
    if (nativeMachine == IMAGE_FILE_MACHINE_AMD64 && x64)
        return &*x64;
    if (nativeMachine == IMAGE_FILE_MACHINE_ARM64 && arm64)
        return &*arm64;
    return nullptr;
}

Result<UpdateManifest> ParseManifest(std::string_view json) noexcept
try
{
    Require(!json.empty() && json.size() <= detail::kManifestLimit && json.find('\0') == std::string_view::npos);
    // 限制嵌套深度，拒绝同一对象内的重复键，避免校验工具与客户端对同一清单理解不同。
    std::vector<std::set<std::string>> objects;
    const auto document = Json::parse(json, [&](int depth, Json::parse_event_t event, const Json& value) {
        Require(depth <= 32);
        if (event == Json::parse_event_t::object_start)
            objects.emplace_back();
        else if (event == Json::parse_event_t::object_end)
            objects.pop_back();
        else if (event == Json::parse_event_t::key)
            Require(objects.back().insert(value.get_ref<const std::string&>()).second);
        return true;
    });

    UpdateManifest manifest;
    Require(Number(document, "schemaVersion") == 1);
    manifest.schemaVersion = 1;
    manifest.channel = Text(document, "channel");
    Require(manifest.channel == "stable" || manifest.channel == "beta");
    manifest.latestVersion = ParseVersion(Text(document, "latestVersion"));
    const auto build = Number(document, "minOsBuild");
    Require(build <= std::numeric_limits<uint32_t>::max());
    manifest.minOsBuild = static_cast<uint32_t>(build);
    manifest.releaseDate = Text(document, "releaseDate");
    Require(!manifest.releaseDate.empty());
    manifest.releaseNotesZh = Text(document, "releaseNotesZh");
    manifest.releaseNotesEn = Text(document, "releaseNotesEn");
    const auto& packages = document.at("packages");
    manifest.x64 = ParsePackage(packages, "x64");
    manifest.arm64 = ParsePackage(packages, "arm64");
    Require(manifest.x64 || manifest.arm64);
    return manifest;
}
catch (const std::bad_alloc&)
{
    return Fail(E_OUTOFMEMORY);
}
catch (...)
{
    return Fail(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
}
} // namespace gp::services::updater
