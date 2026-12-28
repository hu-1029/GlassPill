#pragma once

#include <gp/base/config/config_store.h>
#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>
#include <gp/base/os/os_info.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/feature.h>
#include <gp/engine/runtime/service_registry.h>

#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>

namespace gp::engine::runtime
{
using EngineStatus = contracts::ipc::EngineStatus;

enum class LoadPath : uint32_t
{
    ShellServiceObject = contracts::ipc::kLoadPathShellServiceObject,
    Injected = contracts::ipc::kLoadPathInjected,
};

enum class ShutdownReason
{
    Normal,
    Unload,
    Abnormal,
};

/// 仅供进程内测试隔离对象、注册表、日志和系统环境。前缀插在 Local\\ 后面。
struct RuntimeTestEnvironment
{
    std::wstring namePrefix;
    std::wstring registryRoot;
    std::wstring dataRoot;
    base::os::OsInfo os;
    bool shiftDown = false;
};

/// 服务装配时借用本次会话已迁移的配置，生命周期覆盖 services.Clear()。
struct StartupContext
{
    const base::config::ConfigStore& config;
    LoadPath loadPath;
};

struct RuntimeOptions
{
    HMODULE module = nullptr;
    LoadPath loadPath = LoadPath::ShellServiceObject;
    std::span<const FeatureRegistration> features{};
    std::function<void(ServiceRegistry&, EngineThread&)> registerServices;
    std::optional<RuntimeTestEnvironment> testEnvironment;
    // 引擎线程同步读取各服务，具体服务类型只在加载器中装配。
    std::function<std::string(const ServiceRegistry&)> diagnosticDetails;
};

/// 每进程一个运行时。不得在 DllMain 中启动或关闭。
class Runtime final : private base::core::NonMovable
{
  public:
    [[nodiscard]] static Runtime& Instance() noexcept;

    /// S_OK 表示已接收启动请求，实际结果由 Status 和共享状态发布。重复加载返回 S_FALSE。
    /// 返回前复制功能清单及标识符；工厂代码和服务回调引用的资源须覆盖其使用期。
    HRESULT Initialize(const RuntimeOptions& options) noexcept;
    /// 外部线程限时等待逆序清理。引擎线程重入时排队关闭，不在功能回调中销毁自身。
    void Shutdown(ShutdownReason reason) noexcept;
    [[nodiscard]] EngineStatus Status() const noexcept;
    /// 只有独立卸载成功且旧线程已退出、实例互斥体已释放，才允许同一 DLL 再次接入。
    [[nodiscard]] bool CanRestartAfterUnload() const noexcept;

  private:
    Runtime() = default;
    ~Runtime() = default;
    struct Session;
    mutable std::mutex m_mutex;
    std::shared_ptr<Session> m_session;
};
} // namespace gp::engine::runtime
