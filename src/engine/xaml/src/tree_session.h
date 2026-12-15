#pragma once

#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/xaml/xaml_host.h>

#include <wil/resource.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace gp::engine::xaml::detail
{
struct TreeState
{
    ElementMirror mirror;
    std::mutex mutex;
    std::vector<std::weak_ptr<XamlHost::Callback>> subscribers;
};

struct Site;

/// 每次 Attach 独享一个会话。旧 TAP 和队列中的旧任务只能访问原会话。
class TreeSession final : public std::enable_shared_from_this<TreeSession>
{
  public:
    TreeSession(runtime::EngineThread& engine, std::shared_ptr<TreeState> tree);
    HRESULT Bind(const std::shared_ptr<Site>& site) noexcept;
    [[nodiscard]] std::shared_ptr<Site> GetSite() const noexcept;
    HRESULT Post(TreeChange::Kind kind, ElementNode node, std::optional<uint32_t> index) noexcept;
    void MarkAdvised(HRESULT result) noexcept;
    HRESULT WaitForAdvised(DWORD timeoutMs) const noexcept;
    void Close() noexcept;
    [[nodiscard]] bool Closed() const noexcept
    {
        return m_closed.load();
    }
    void WaitForClose() const noexcept
    {
        m_closed.wait(false);
    }

  private:
    void Apply(TreeChange::Kind kind, ElementNode node, std::optional<uint32_t> index);

    runtime::EngineThread& m_engine;
    std::shared_ptr<TreeState> m_tree;
    std::atomic<bool> m_closed{false};
    std::atomic<HRESULT> m_readyResult{E_PENDING};
    wil::unique_event m_readyEvent;
    std::shared_ptr<Site> m_site;
};

/// 仅在创建 TAP 和内部解析对象时查找当前会话，系统回调不重新查找。
[[nodiscard]] std::shared_ptr<TreeSession> CurrentSession() noexcept;
HRESULT PublishSession(const std::shared_ptr<TreeSession>& session) noexcept;
} // namespace gp::engine::xaml::detail
