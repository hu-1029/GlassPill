#pragma once

#include <gp/base/config/value.h>
#include <gp/base/core/win32.h>
#include <gp/engine/xaml/element_mirror.h>
#include <gp/engine/xaml/rule.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace gp::engine::xaml
{
struct GradientStopSnapshot
{
    double offset = 0.0;
    base::config::Color color{};
};

/// 在元素所属 UI 线程上采集的只读画刷快照（不暴露 WinRT 类型）。
struct BrushSnapshot
{
    std::wstring type;
    std::optional<base::config::Color> color;
    std::optional<double> opacity;
    std::optional<double> tintOpacity;
    std::optional<double> tintLuminosityOpacity;
    std::optional<std::wstring> backgroundSource;
    std::optional<base::config::Color> fallbackColor;
    std::vector<GradientStopSnapshot> gradientStops;
};

/// 单个可视树元素的结构信息与 UI 线程实时属性快照。
struct ElementSnapshot
{
    ElementHandle handle = 0;
    ElementHandle parent = 0;
    DWORD threadId = 0;
    std::wstring type;
    std::wstring name;
    uint32_t childCount = 0;
    std::vector<ElementHandle> children;

    bool inspected = false;
    double actualWidth = 0.0;
    double actualHeight = 0.0;
    double opacity = 1.0;
    std::wstring visibility;
    Thickness margin{};
    std::optional<BrushSnapshot> background;
    std::optional<BrushSnapshot> fill;
};

/// 按 DFS 前序快照镜像中的可视树，并在各元素所属 UI 线程上批量读取实时属性。
/// 队列已关闭或超时的 UI 线程对应元素保留镜像基础信息（inspected = false），不阻塞调用方。
HRESULT InspectTree(const ElementMirror& mirror, std::vector<ElementSnapshot>& snapshots,
                    DWORD perThreadTimeoutMs = 5000) noexcept;
} // namespace gp::engine::xaml
