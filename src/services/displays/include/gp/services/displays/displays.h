#pragma once

#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/display_snapshot.h>
#include <gp/contracts/settings/profile_capabilities.h>

#include <memory>

namespace gp::services::displays
{
namespace ipc = gp::contracts::ipc;

enum class Capability : uint64_t
{
    Topology = 1,
    Binding = 2
};

// 当前世代是探测记录的寿命上限。调用者不能把旧构建的成功结论移到新设备。
struct Probe
{
    ipc::DisplayEpoch epoch;
    uint32_t build, revision, architecture;
    Capability capability;
    contracts::settings::ProbeOutcome outcome;
    HRESULT status;
};

[[nodiscard]] gp::Result<Probe> Inspect(const ipc::DisplaySnapshot& snapshot, ipc::DisplayEpoch expected,
                                        Capability capability) noexcept;

// 可替换的单次原始采样。只有 Publisher 规范化后的值才可用于绑定。
using Capture = ipc::DisplaySnapshot (*)(ipc::DisplayEpoch) noexcept;

class Publisher
{
  public:
    Publisher() noexcept;
    ~Publisher() noexcept;
    Publisher(const Publisher&) = delete;
    Publisher& operator=(const Publisher&) = delete;

    // 生命周期由宿主线程串行管理。变更广播只撤销旧世代并排队，不在窗口过程访问设备。
    [[nodiscard]] HRESULT Start(uint64_t session, Capture capture = nullptr,
                                std::wstring_view name = contracts::ids::kDisplaySnapshotName) noexcept;
    void Refresh() noexcept;
    void Stop() noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    uint64_t m_lastGeneration = 0;
};
} // namespace gp::services::displays
