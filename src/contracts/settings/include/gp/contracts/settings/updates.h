#pragma once

#include <gp/base/config/setting.h>

namespace gp::contracts::settings::updates
{
// 仅宿主写入，记录实际尝试的 UTC Unix 秒，失败重启也要节流。
inline constexpr base::config::Setting<uint32_t> kLastCheckUtc{L"Runtime", L"LastUpdateCheckUtc", 0U};

// 只作为菜单与关于页的提示，记录发现更新时的本机版本，升级后自动失效。
// 下载地址、摘要与发布者不得从这里读取。
inline const base::config::Setting<std::wstring> kAvailableFor{L"Runtime", L"UpdateAvailableFor", {}};
} // namespace gp::contracts::settings::updates
