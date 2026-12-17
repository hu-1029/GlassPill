#pragma once

// 设置中心共享上下文：向各页面注入配置存储、窗口句柄回调与跨进程对象名，便于生产运行与离线单测隔离。

#include <gp/base/config/config_store.h>
#include <gp/base/config/setting.h>
#include <gp/base/core/win32.h>
#include <gp/contracts/ids/ids.h>
#include <gp/ui/framework/element.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <utility>

namespace gp::apps::settings
{

/// 与 engine/safety 中崩溃计数器一致的注册表位置（仅通过 base/config 读写，避免依赖 engine）。
inline constexpr base::config::Setting<uint32_t> kConsecutiveFailuresSetting{L"Runtime", L"ConsecutiveFailures", 0U};
inline constexpr uint32_t kSafeModeCrashThreshold = 3U;

struct AppContext
{
    base::config::ConfigStore* configStore = nullptr;
    std::function<HWND()> ownerWindow;
    std::function<void()> onLanguageChanged;
    std::wstring sharedStateName = contracts::ids::kSharedStateName;
    std::wstring statusEventName = contracts::ids::kEngineStatusEvent;
    HKEY configWatchRoot = HKEY_CURRENT_USER;
    std::wstring configWatchSubKey = contracts::ids::kRegistryRoot;
    bool interactive = true;
};

/// 向父控件追加子控件并返回引用；分配或挂载失败时抛出 std::bad_alloc。
template <class T, class... Args> T& AddChildElement(ui::framework::Element& parent, Args&&... args)
{
    auto child = std::make_unique<T>(std::forward<Args>(args)...);
    T& view = *child;
    if (FAILED(parent.AddChild(std::move(child))))
    {
        throw std::bad_alloc{};
    }
    return view;
}

} // namespace gp::apps::settings
