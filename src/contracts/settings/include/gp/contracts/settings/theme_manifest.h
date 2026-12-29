#pragma once

#include <gp/base/config/package.h>
#include <gp/contracts/settings/profile_capabilities.h>

#include <algorithm>
#include <map>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace gp::contracts::settings
{
struct ThemeEntry
{
    ProfileV2 profile;
    bool required = true;
    std::string font;
    bool operator==(const ThemeEntry&) const = default;
};

struct ThemeManifest
{
    // 旧单记录保留原始格式。补齐作者和许可后可显式封装为数据包。
    bool standalone = false;
    std::string author;
    std::string license;
    std::vector<ThemeEntry> entries;
    std::vector<base::config::PackageAsset> assets;
    bool operator==(const ThemeManifest&) const = default;
};

namespace theme_detail
{
[[nodiscard]] inline HRESULT CheckEntries(const ThemeManifest& manifest)
{
    std::set<std::pair<uint32_t, uint64_t>> keys;
    std::set<ProfileResource> referenced;
    for (const auto& entry : manifest.entries)
    {
        const auto& p = entry.profile;
        if ((!manifest.standalone && !p.module) || !keys.emplace(p.module, p.display).second)
            return kInvalidProfile;
        std::set<ProfileResource> unique;
        for (const auto& digest : p.resources)
        {
            if (!unique.insert(digest).second)
                return kInvalidProfile;
            referenced.insert(digest);
        }
    }
    // 缺少引用的图片可列入差异，包中夹带的无主资源则拒绝。
    for (const auto& asset : manifest.assets)
        if (!referenced.contains(asset.digest))
            return kInvalidProfile;
    return S_OK;
}
} // namespace theme_detail

[[nodiscard]] inline gp::Result<base::config::PackageBytes> SerializeTheme(const ThemeManifest& manifest) noexcept
try
{
    if (manifest.entries.size() > base::config::kRecordLimit || manifest.assets.size() > base::config::kAssetLimit)
        return gp::Fail(base::config::kPackageTooLarge);
    base::config::DataPackage package;
    if (manifest.author.size() > base::config::kPackageLabelLimit ||
        manifest.license.size() > base::config::kPackageLicenseLimit)
        return gp::Fail(kInvalidProfile);
    package.author = manifest.author;
    package.license = manifest.license;
    for (const auto& entry : manifest.entries)
    {
        if (entry.font.size() > base::config::kPackageLabelLimit)
            return gp::Fail(kInvalidProfile);
        auto body = SerializeProfile(entry.profile);
        GP_RETURN_IF_FAILED_RESULT(body);
        package.records.push_back({entry.required, entry.font, std::move(body).Value()});
    }
    const auto hr = theme_detail::CheckEntries(manifest);
    if (FAILED(hr))
        return gp::Fail(hr);
    if (manifest.standalone)
    {
        if (package.records.size() != 1 || !manifest.author.empty() || !manifest.license.empty() ||
            !manifest.assets.empty() || !package.records.front().font.empty() || !package.records.front().required)
            return gp::Fail(kInvalidProfile);
        return gp::Ok(std::move(package.records.front().body));
    }
    size_t remaining = base::config::kPayloadLimit;
    for (const auto& asset : manifest.assets)
    {
        if (asset.rgba.size() > remaining || asset.path.size() > base::config::kPackagePathLimit)
            return gp::Fail(base::config::kPackageTooLarge);
        remaining -= asset.rgba.size();
        package.assets.push_back(asset);
    }
    return base::config::EncodePackage(package);
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}

[[nodiscard]] inline gp::Result<ThemeManifest> DeserializeTheme(std::span<const uint8_t> bytes) noexcept
try
{
    ThemeManifest manifest;
    // 旧格式的首字为 schema。仅识别明确的旧头，不在新包校验失败后降级重试。
    uint32_t prefix = 0;
    auto header = bytes;
    if (!profile_detail::Take(header, prefix))
        return gp::Fail(kInvalidProfile);
    if (prefix == kProfileSchema)
    {
        auto profile = DeserializeProfile(bytes);
        GP_RETURN_IF_FAILED_RESULT(profile);
        manifest.standalone = true;
        manifest.entries.push_back({std::move(profile).Value(), true, {}});
    }
    else
    {
        auto decoded = base::config::DecodePackage(bytes);
        GP_RETURN_IF_FAILED_RESULT(decoded);
        auto& package = decoded.Value();
        manifest.author = std::move(package.author);
        manifest.license = std::move(package.license);
        manifest.assets = std::move(package.assets);
        for (auto& record : package.records)
        {
            auto profile = DeserializeProfile(record.body);
            GP_RETURN_IF_FAILED_RESULT(profile);
            manifest.entries.push_back({std::move(profile).Value(), record.required, std::move(record.font)});
        }
    }
    const auto hr = theme_detail::CheckEntries(manifest);
    if (FAILED(hr))
        return gp::Fail(hr);
    return gp::Ok(std::move(manifest));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}

// 以下声明全部由本机模块或组装方提供，不存在于包格式中。首版只允许枚举型字段。
struct ThemeField
{
    uint64_t capability = 0;
    std::vector<std::vector<uint8_t>> allowed;
};
struct ThemeModule
{
    ProfileTarget target;
    bool available = false;
    bool selected = false;
    uint64_t known = 0;
    std::map<uint32_t, ThemeField> fields;
    std::vector<std::string> fonts;
    std::vector<ProfileResource> images;
    // 可替代的服务编号及本模块为此必须验证的能力。只提供候选，不跨模块复制字段。
    std::map<uint32_t, uint64_t> alternativesFor;
};

struct ThemeDifference
{
    bool readOnly = false;
    bool missingService = false;
    bool missingDisplay = false;
    bool missingFont = false;
    std::vector<ProfileResource> missingImages;
    ProfileAssessment assessment;
    // 候选取自可用目标、本地资源或本次验证成功的能力，必须另行选择。
    std::vector<uint64_t> displays;
    std::vector<ProfileTarget> substituteServices;
    std::string substituteFont;
    std::vector<ProfileResource> substituteImages;
    uint64_t substitutes = 0;
    std::vector<uint32_t> ignoredFields;
    std::vector<uint32_t> selectedFields;
};

struct ThemePreview
{
    ThemeManifest manifest;
    std::vector<ThemeDifference> differences; // 与 entries 一一对应
};

namespace theme_detail
{
inline HRESULT Compare(const ThemeEntry& entry, std::span<const ThemeModule> modules,
                       std::span<const CapabilityProbe> probes, const std::set<ProfileResource>& embedded,
                       ThemeDifference& diff)
{
    const auto& p = entry.profile;
    if (!p.module)
    {
        diff.readOnly = true;
        return S_OK;
    }
    bool known = false;
    const ThemeModule* active = nullptr;
    for (const auto& module : modules)
    {
        if (module.target.module != p.module)
            continue;
        known = true;
        if (!module.available)
            continue;
        if (module.target.display != p.display)
            diff.displays.push_back(module.target.display);
        else if (active)
            return E_INVALIDARG;
        else
            active = &module;
    }
    if (!known && entry.required)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    diff.missingService = !active && diff.displays.empty();
    diff.missingDisplay = !active && !diff.displays.empty();
    if (!diff.missingDisplay)
        diff.displays.clear();
    if (diff.missingService)
    {
        for (const auto& module : modules)
        {
            const auto it = module.alternativesFor.find(p.module);
            if (!module.available || module.target.display != p.display || it == module.alternativesFor.end() ||
                !it->second)
                continue;
            ProfileV2 candidate;
            candidate.module = module.target.module;
            candidate.display = p.display;
            candidate.capabilities.required = it->second;
            const auto checked = AssessProfile(candidate, module.target, module.known, probes);
            if (!checked)
                return checked.Error();
            if (!checked.Value().missingRequired)
                diff.substituteServices.push_back(module.target);
        }
    }

    diff.missingFont =
        !entry.font.empty() && (!active || std::ranges::find(active->fonts, entry.font) == active->fonts.end());
    if (diff.missingFont && active && !active->fonts.empty())
        diff.substituteFont = active->fonts.front();
    for (const auto& digest : p.resources)
        if (!embedded.contains(digest) &&
            (!active || std::ranges::find(active->images, digest) == active->images.end()))
            diff.missingImages.push_back(digest);
    if (!active)
        return S_OK;
    if (!diff.missingImages.empty())
        diff.substituteImages = active->images;

    const auto assessed = AssessProfile(p, active->target, active->known, probes);
    if (!assessed)
        return assessed.Error();
    diff.assessment = assessed.Value();
    for (const auto& probe : probes)
    {
        if (probe.target != active->target ||
            !(probe.capability & (diff.assessment.missingRequired | diff.assessment.missingOptional)) ||
            !std::has_single_bit(probe.fallback) || !(probe.fallback & active->known))
            continue;
        ProfileV2 candidate;
        candidate.module = p.module;
        candidate.display = p.display;
        candidate.capabilities.required = probe.fallback;
        const auto check = AssessProfile(candidate, active->target, active->known, probes);
        if (!check)
            return check.Error();
        diff.substitutes |= check.Value().verified;
    }

    const bool ready =
        active->selected && !diff.assessment.missingRequired && !diff.missingFont && diff.missingImages.empty();
    for (const auto& [id, value] : p.optionalFields)
    {
        const auto it = active->fields.find(id);
        if (it == active->fields.end())
        {
            diff.ignoredFields.push_back(id);
            continue;
        }
        const auto& rule = it->second;
        if (std::ranges::find(rule.allowed, value) == rule.allowed.end())
            return kInvalidProfile;
        if ((rule.capability & ~diff.assessment.verified) != 0)
            diff.ignoredFields.push_back(id);
        else if (ready)
            diff.selectedFields.push_back(id);
    }
    return S_OK;
}
} // namespace theme_detail

// 不接受已构造的预览作为授权，不写配置。提交方仍须重检当前基线、目标和探测凭据。
[[nodiscard]] inline gp::Result<ThemePreview> PreviewTheme(std::span<const uint8_t> bytes,
                                                           std::span<const ThemeModule> modules,
                                                           std::span<const CapabilityProbe> probes) noexcept
try
{
    auto decoded = DeserializeTheme(bytes);
    GP_RETURN_IF_FAILED_RESULT(decoded);
    ThemePreview result;
    result.manifest = std::move(decoded).Value();
    std::set<ProfileResource> embedded;
    for (const auto& asset : result.manifest.assets)
        embedded.insert(asset.digest);
    for (const auto& entry : result.manifest.entries)
    {
        const auto hr = theme_detail::Compare(entry, modules, probes, embedded, result.differences.emplace_back());
        if (FAILED(hr))
            return gp::Fail(hr);
    }
    return gp::Ok(std::move(result));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}
} // namespace gp::contracts::settings
