#pragma once

#include <gp/engine/hook/hook_registry.h>

#include <wil/resource.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <roapi.h>

namespace gp::engine::xaml::detail
{
// 引擎 STA 管理装卸，激活线程只竞争一次挂入权。注册表和模块探测可由离线测试替换。
class EarlyAttach final : public std::enable_shared_from_this<EarlyAttach>
{
  public:
    using Install = std::function<HRESULT(const hook::IatHookSpec&)>;
    using Remove = std::function<HRESULT()>;
    using Attach = std::function<HRESULT()>;

    EarlyAttach(Install install, Remove remove, Attach attach, std::function<void()> wake);
    static constexpr std::string_view kGroup = "xaml.early_attach";

    // E_PENDING 表示等待激活，S_OK 表示已发起连接，其余错误退回普通路径。
    HRESULT OnModule(wil::unique_hmodule module) noexcept;
    HRESULT Poll(bool expired) noexcept;
    void Stop() noexcept;

  private:
    enum class Phase
    {
        Waiting,
        Armed,
        Attaching,
        Attached,
        Fallback,
        Stopped
    };
    static HRESULT WINAPI Activate(HSTRING name, REFIID iid, void** factory) noexcept;
    void Trigger() noexcept;

    Install m_install;
    Remove m_remove;
    Attach m_attach;
    std::mutex m_mutex;
    std::function<void()> m_wake;
    wil::unique_hmodule m_module;
    std::atomic<Phase> m_phase{Phase::Waiting};
    bool m_installed = false;
};
} // namespace gp::engine::xaml::detail
