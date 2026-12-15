#pragma once

#include <gp/base/core/win32.h>

#include <algorithm>
#include <cstdint>
#include <cwchar>
#include <guiddef.h>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace gp::tools::xaml_dump
{
/// xaml_dump_tap.dll 专用 XAML 诊断 TAP CLSID（仅工具使用，不占用产品 CLSID）。
/// {8F4B2C91-5E3A-4D72-A6B1-39C0E74F18D4}
inline constexpr GUID CLSID_GlassXamlDumpTap = {
    0x8F4B2C91UL,
    0x5E3AU,
    0x4D72U,
    {0xA6U, 0xB1U, 0x39U, 0xC0U, 0xE7U, 0x4FU, 0x18U, 0xD4U},
};

/// 跨进程同步对象名称：Request/Done 与 B06-S7 约定保持一致。
inline constexpr wchar_t kRequestEventName[] = L"Local\\GlassPill.XamlDump.Request";
inline constexpr wchar_t kDoneEventName[] = L"Local\\GlassPill.XamlDump.Done";
inline constexpr wchar_t kAliveEventPrefix[] = L"Local\\GlassPill.XamlDump.Alive.";
inline constexpr wchar_t kClientMutexName[] = L"Local\\GlassPill.XamlDump.ClientMutex";
inline constexpr wchar_t kSharedExchangeName[] = L"Local\\GlassPill.XamlDump.Shared.v1";

inline constexpr uint32_t kSharedMagic = 0x444D5847U; // "GXMD"
inline constexpr uint32_t kSharedVersion = 1U;
inline constexpr DWORD kDefaultTimeoutMs = 30000U;
inline constexpr DWORD kMaxTimeoutMs = 600000U;

/// xaml_dump.exe 与 xaml_dump_tap.dll 之间的参数及结果交换区。
struct DumpExchange
{
    uint32_t tapPid = 0;
    uint32_t requestId = 0;
    uint32_t completedRequestId = 0;
    int32_t lastHresult = 0;
    uint32_t totalElementCount = 0;
    uint32_t exportedElementCount = 0;
    wchar_t filter[256]{};
    wchar_t requestedOutPath[1024]{};
    wchar_t actualOutPath[1024]{};
    wchar_t errorMessage[512]{};
};

static_assert(std::is_trivially_copyable_v<DumpExchange>, "DumpExchange 必须为 trivially copyable 类型。");

/// 将宽字符串安全复制到定长缓冲区并保证末尾 NUL；超出容量时返回 false 且不截断写入。
[[nodiscard]] inline bool CopyWideToFixedBuffer(std::wstring_view src, std::span<wchar_t> dst) noexcept
{
    if (dst.empty() || src.size() >= dst.size())
    {
        return false;
    }
    std::ranges::fill(dst, L'\0');
    if (!src.empty())
    {
        std::ranges::copy(src, dst.begin());
    }
    return true;
}

/// 从定长缓冲区安全读取以 NUL 结尾的宽字符串，即使缓冲区未以 NUL 终止也不越界。
[[nodiscard]] inline std::wstring ReadWideFromFixedBuffer(std::span<const wchar_t> src)
{
    const size_t len = ::wcsnlen(src.data(), src.size());
    return std::wstring(src.data(), len);
}

/// 生成进程存活标记事件名，用于判断指定 explorer PID 是否已驻留 xaml_dump_tap.dll。
[[nodiscard]] inline std::wstring MakeAliveEventName(DWORD explorerPid)
{
    return std::wstring(kAliveEventPrefix) + std::to_wstring(explorerPid);
}
} // namespace gp::tools::xaml_dump
