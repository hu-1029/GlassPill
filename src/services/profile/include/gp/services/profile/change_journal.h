#pragma once

#include <gp/base/config/private_file.h>
#include <gp/contracts/settings/profile_capabilities.h>

#include <compare>
#include <mutex>
#include <span>
#include <vector>

namespace gp::services::profile
{
// 只接受模块从清单中显式选定的字段。目标、能力表和字段白名单由受信任的模块提供。
struct ModuleChange
{
    contracts::settings::ProfileV2 profile;
    contracts::settings::ProfileTarget target;
    uint64_t known = 0;
    std::vector<uint32_t> fields;
};

struct FieldKey
{
    uint32_t module = 0;
    uint64_t display = 0;
    uint32_t field = 0;
    auto operator<=>(const FieldKey&) const = default;
};

struct FieldValue
{
    // 空字节串与不存在的字段不同。owner 为零表示没有事务持有。
    bool present = false;
    std::vector<uint8_t> bytes;
    uint64_t owner = 0;
    bool operator==(const FieldValue&) const = default;
};

struct ChangeStep
{
    FieldKey key;
    FieldValue original;
    FieldValue target;
};

struct Receipt
{
    uint64_t transaction = 0;
    uint32_t step = 0; // 从一开始，顺序确认。
};

struct JournalSnapshot
{
    uint64_t revision = 0;
    uint64_t lastId = 0;
    uint64_t undoId = 0;
    bool recoveryRequired = false;
    std::vector<ChangeStep> committed;
    std::vector<FieldKey> conflicts;
};

// 每个实例独占一名用户的写入权。重开后先 Recover，不能接续前一进程未确认的写入。
// 仅同步调用，不持有输入引用。任何失败都不得发布新配置，修复存储错误后可重试恢复。
class ChangeJournal final
{
  public:
    using File = base::config::PrivateFile;
    using Modules = std::span<const ModuleChange>;
    using Probes = std::span<const contracts::settings::CapabilityProbe>;

    [[nodiscard]] static gp::Result<std::unique_ptr<ChangeJournal>> OpenForCurrentUser() noexcept;
    // 仅供受信任的组装方注入两个独立且已加锁的存储。不得从清单或导入路径构造。
    ChangeJournal(std::unique_ptr<File> journal, std::unique_ptr<File> fields) noexcept;

    // 单独保存探测方的诊断证据。提交仍须提供当次有效的目标和能力记录。
    [[nodiscard]] HRESULT RecordProbes(Probes probes) noexcept;
    [[nodiscard]] gp::Result<contracts::settings::CapabilityProbe> LookupProbe(
        const contracts::settings::ProfileTarget& target, uint64_t capability) noexcept;

    [[nodiscard]] HRESULT Preflight(uint64_t id, Modules modules, Probes probes) noexcept;
    // 完整同步路径。分步路径的调用方在失败或超时时自行 Cancel。
    [[nodiscard]] HRESULT Execute(uint64_t id, Modules modules, Probes probes) noexcept;
    [[nodiscard]] HRESULT Begin(uint64_t id, Modules modules, Probes probes) noexcept;
    [[nodiscard]] gp::Result<Receipt> ApplyNext(uint64_t id) noexcept;
    [[nodiscard]] HRESULT Acknowledge(Receipt receipt) noexcept;
    [[nodiscard]] HRESULT Commit(uint64_t id, Modules modules, Probes probes) noexcept;
    [[nodiscard]] HRESULT Cancel(uint64_t id) noexcept;
    [[nodiscard]] HRESULT Rollback(uint64_t id, uint64_t revision) noexcept;
    [[nodiscard]] HRESULT Recover() noexcept;
    [[nodiscard]] HRESULT RestoreBeforeUninstall() noexcept;

    [[nodiscard]] gp::Result<JournalSnapshot> Inspect() noexcept;
    // 读取已发布配置。中断期间拒绝读取半套字段，诊断使用 Inspect 中的上次有效快照。
    [[nodiscard]] gp::Result<FieldValue> ReadField(FieldKey key) noexcept;
    // 独立的手动修改会释放事务所有权，即使写入内容恰好相同。
    [[nodiscard]] HRESULT WriteUserField(FieldKey key, std::span<const uint8_t> bytes) noexcept;

  private:
    struct Session;
    template <class Fn> HRESULT Run(Fn&& fn) noexcept;
    std::unique_ptr<File> m_journal;
    std::unique_ptr<File> m_fields;
    std::mutex m_mutex;
    uint64_t m_active = 0;
};
} // namespace gp::services::profile
