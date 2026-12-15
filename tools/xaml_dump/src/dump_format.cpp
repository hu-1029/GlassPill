#include "dump_format.h"

#include <gp/base/core/strings.h>

#include <cmath>
#include <format>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gp::tools::xaml_dump
{
namespace
{
using Json = nlohmann::ordered_json;
using gp::base::core::ToLower;
using gp::base::core::WideToUtf8;
using gp::engine::xaml::BrushSnapshot;
using gp::engine::xaml::ElementHandle;
using gp::engine::xaml::ElementSnapshot;

double FiniteOrZero(double value, double fallback = 0.0) noexcept
{
    return std::isfinite(value) ? value : fallback;
}

Json SerializeBrush(const std::optional<BrushSnapshot>& brush)
{
    if (!brush)
    {
        return nullptr;
    }

    Json object = Json::object();
    object["type"] = WideToUtf8(brush->type);
    if (brush->color)
    {
        object["color"] = FormatColorArgb(*brush->color);
    }
    else
    {
        object["color"] = nullptr;
    }
    if (brush->opacity)
    {
        object["opacity"] = FiniteOrZero(*brush->opacity, 1.0);
    }
    if (brush->tintOpacity)
    {
        object["tintOpacity"] = FiniteOrZero(*brush->tintOpacity, 0.0);
    }
    if (brush->tintLuminosityOpacity)
    {
        object["tintLuminosityOpacity"] = FiniteOrZero(*brush->tintLuminosityOpacity, 0.0);
    }
    if (brush->backgroundSource)
    {
        object["backgroundSource"] = WideToUtf8(*brush->backgroundSource);
    }
    if (brush->fallbackColor)
    {
        object["fallbackColor"] = FormatColorArgb(*brush->fallbackColor);
    }
    if (!brush->gradientStops.empty())
    {
        Json stops = Json::array();
        for (const auto& stop : brush->gradientStops)
        {
            Json stopObj = Json::object();
            stopObj["offset"] = FiniteOrZero(stop.offset, 0.0);
            stopObj["color"] = FormatColorArgb(stop.color);
            stops.push_back(std::move(stopObj));
        }
        object["gradientStops"] = std::move(stops);
    }
    return object;
}

Json BuildNodeJson(size_t index, std::span<const ElementSnapshot> snapshots,
                   const std::unordered_map<ElementHandle, size_t>& lookup, const std::vector<bool>& keep,
                   const std::vector<bool>& matched, bool hasFilter, std::unordered_set<ElementHandle>& emitted,
                   DumpStats& stats)
{
    const auto& node = snapshots[index];
    emitted.insert(node.handle);
    ++stats.exportedElements;
    if (node.inspected)
    {
        ++stats.inspectedElements;
    }

    Json obj = Json::object();
    obj["handle"] = node.handle;
    obj["type"] = WideToUtf8(node.type);
    obj["name"] = WideToUtf8(node.name);
    obj["threadId"] = node.threadId;
    obj["inspected"] = node.inspected;
    obj["actualWidth"] = FiniteOrZero(node.actualWidth, 0.0);
    obj["actualHeight"] = FiniteOrZero(node.actualHeight, 0.0);
    obj["opacity"] = FiniteOrZero(node.opacity, 1.0);
    obj["visibility"] = WideToUtf8(node.visibility);

    Json margin = Json::object();
    margin["left"] = FiniteOrZero(node.margin.left, 0.0);
    margin["top"] = FiniteOrZero(node.margin.top, 0.0);
    margin["right"] = FiniteOrZero(node.margin.right, 0.0);
    margin["bottom"] = FiniteOrZero(node.margin.bottom, 0.0);
    obj["margin"] = std::move(margin);

    obj["background"] = SerializeBrush(node.background);
    obj["fill"] = SerializeBrush(node.fill);
    obj["childCount"] = node.childCount;
    if (hasFilter)
    {
        obj["matched"] = matched[index];
    }

    Json children = Json::array();
    for (const ElementHandle childHandle : node.children)
    {
        const auto it = lookup.find(childHandle);
        if (it == lookup.end())
        {
            continue;
        }
        const size_t childIndex = it->second;
        if (!keep[childIndex] || emitted.contains(childHandle))
        {
            continue;
        }
        children.push_back(BuildNodeJson(childIndex, snapshots, lookup, keep, matched, hasFilter, emitted, stats));
    }
    obj["children"] = std::move(children);
    return obj;
}
} // namespace

std::string FormatColorArgb(base::config::Color color)
{
    return std::format("#{:02X}{:02X}{:02X}{:02X}", color.a, color.r, color.g, color.b);
}

std::wstring BuildDefaultDumpFileName(uint32_t build, uint32_t ubr, const SYSTEMTIME& localTime)
{
    return std::format(L"xaml-{}.{}-{:04}{:02}{:02}-{:02}{:02}{:02}.json", build, ubr, localTime.wYear,
                       localTime.wMonth, localTime.wDay, localTime.wHour, localTime.wMinute, localTime.wSecond);
}

std::string FormatLocalTimestamp(const SYSTEMTIME& localTime)
{
    return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}", localTime.wYear, localTime.wMonth, localTime.wDay,
                       localTime.wHour, localTime.wMinute, localTime.wSecond);
}

std::string FormatMachineArch(USHORT nativeMachine)
{
    switch (nativeMachine)
    {
    case IMAGE_FILE_MACHINE_AMD64:
        return "x64";
    case IMAGE_FILE_MACHINE_ARM64:
        return "arm64";
    case IMAGE_FILE_MACHINE_I386:
        return "x86";
    default:
        return "unknown";
    }
}

DumpDocument BuildDumpDocument(std::span<const ElementSnapshot> snapshots, const DumpMetadata& metadata)
{
    DumpDocument document;
    document.stats.totalElements = static_cast<uint32_t>(snapshots.size());

    std::unordered_map<ElementHandle, size_t> lookup;
    lookup.reserve(snapshots.size());
    std::unordered_set<DWORD> threads;
    for (size_t i = 0; i < snapshots.size(); ++i)
    {
        if (snapshots[i].handle != 0)
        {
            lookup.emplace(snapshots[i].handle, i);
        }
        if (snapshots[i].threadId != 0)
        {
            threads.insert(snapshots[i].threadId);
        }
    }
    document.stats.uiThreadCount = static_cast<uint32_t>(threads.size());

    const bool hasFilter = !metadata.filter.empty();
    std::vector<bool> keep(snapshots.size(), !hasFilter);
    std::vector<bool> matched(snapshots.size(), false);

    if (hasFilter)
    {
        const std::wstring needle = ToLower(metadata.filter);
        for (size_t i = 0; i < snapshots.size(); ++i)
        {
            const std::wstring lowerType = ToLower(snapshots[i].type);
            const std::wstring lowerName = ToLower(snapshots[i].name);
            if (lowerType.find(needle) == std::wstring::npos && lowerName.find(needle) == std::wstring::npos)
            {
                continue;
            }
            matched[i] = true;
            // 沿 parent 链向上标记直至根节点，确保导出结果保留完整祖先链。
            std::unordered_set<ElementHandle> visitedAncestors;
            size_t current = i;
            while (true)
            {
                keep[current] = true;
                const ElementHandle parentHandle = snapshots[current].parent;
                if (parentHandle == 0 || !visitedAncestors.insert(parentHandle).second)
                {
                    break;
                }
                const auto parentIt = lookup.find(parentHandle);
                if (parentIt == lookup.end())
                {
                    break;
                }
                current = parentIt->second;
            }
        }
    }

    Json roots = Json::array();
    std::unordered_set<ElementHandle> emitted;
    emitted.reserve(snapshots.size());
    for (size_t i = 0; i < snapshots.size(); ++i)
    {
        const auto& node = snapshots[i];
        if (!keep[i] || node.handle == 0 || emitted.contains(node.handle))
        {
            continue;
        }
        const bool isRoot = (node.parent == 0) || !lookup.contains(node.parent);
        if (!isRoot)
        {
            continue;
        }
        roots.push_back(BuildNodeJson(i, snapshots, lookup, keep, matched, hasFilter, emitted, document.stats));
    }
    document.stats.rootCount = static_cast<uint32_t>(roots.size());

    Json osObj = Json::object();
    osObj["major"] = metadata.osInfo.major;
    osObj["minor"] = metadata.osInfo.minor;
    osObj["build"] = metadata.osInfo.build;
    osObj["ubr"] = metadata.osInfo.ubr;
    osObj["displayVersion"] = WideToUtf8(metadata.osInfo.displayVersion);
    osObj["editionId"] = WideToUtf8(metadata.osInfo.editionId);
    osObj["arch"] = FormatMachineArch(metadata.osInfo.nativeMachine);

    Json statsObj = Json::object();
    statsObj["totalElements"] = document.stats.totalElements;
    statsObj["exportedElements"] = document.stats.exportedElements;
    statsObj["inspectedElements"] = document.stats.inspectedElements;
    statsObj["rootCount"] = document.stats.rootCount;
    statsObj["uiThreadCount"] = document.stats.uiThreadCount;

    Json rootDoc = Json::object();
    rootDoc["schemaVersion"] = kDumpSchemaVersion;
    rootDoc["generatedAt"] = FormatLocalTimestamp(metadata.localTime);
    rootDoc["processId"] = metadata.processId;
    rootDoc["os"] = std::move(osObj);
    if (hasFilter)
    {
        rootDoc["filter"] = WideToUtf8(metadata.filter);
    }
    else
    {
        rootDoc["filter"] = nullptr;
    }
    rootDoc["stats"] = std::move(statsObj);
    rootDoc["roots"] = std::move(roots);

    document.json = std::move(rootDoc);
    return document;
}
} // namespace gp::tools::xaml_dump
