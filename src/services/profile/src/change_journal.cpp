#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/profile_protocol.h>
#include <gp/services/profile/change_journal.h>

#include <wil/result.h>

#include <algorithm>
#include <array>
#include <bit>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <utility>

namespace gp::services::profile
{
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(FieldKey, module, display, field)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(FieldValue, present, bytes, owner)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(ChangeStep, key, original, target)

namespace
{
namespace settings = contracts::settings;
using Json = nlohmann::json;
using File = ChangeJournal::File;
using Steps = std::vector<ChangeStep>;
using Fields = std::map<FieldKey, FieldValue>;
using ProbeKey = std::array<uint64_t, 8>;
using ProbeResult = std::array<uint64_t, 3>;
constexpr HRESULT kConflict = contracts::ipc::kProfileConflict;
constexpr HRESULT kInvalid = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
constexpr HRESULT kBusy = HRESULT_FROM_WIN32(ERROR_BUSY);

ProbeKey Index(const settings::ProfileTarget& target, uint64_t capability)
{
    return {target.module, target.build,          target.buildRevision, target.architecture,
            target.view,   target.adapterVersion, target.display,       capability};
}

enum class Action
{
    Idle,
    Applying,
    Undo,
    Uninstall
};

// pending 独立于最后一次发布。undo 只撤销最近一笔，owned 累计保存卸载所需的最早原值。
struct State
{
    uint64_t revision = 0;
    uint64_t lastId = 0;
    uint64_t undoId = 0;
    Action action = Action::Idle;
    uint32_t confirmed = 0;
    Json plan;
    Steps pending;
    Steps undo;
    Steps owned;
    Steps previous;
    std::vector<FieldKey> conflicts;
    std::map<ProbeKey, ProbeResult> probes;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(State, revision, lastId, undoId, action, confirmed, plan, pending, undo, owned,
                                   previous, conflicts, probes)

template <class T> HRESULT Load(File& file, const char* type, T& result)
{
    const auto raw = file.Read();
    if (raw.Failed())
        return raw.Error() == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? S_OK : raw.Error();
    const auto doc = Json::from_cbor(raw.Value());
    if (doc.at("type") != type)
        return kInvalid;
    if (doc.at("version") != 1)
        return settings::kProfileVersionMismatch;
    doc.at("data").get_to(result);
    return S_OK;
}

template <class T> HRESULT Save(File& file, const char* type, const T& data)
{
    const auto bytes = Json::to_cbor(Json{{"type", type}, {"version", 1}, {"data", data}});
    return file.Replace(bytes);
}

bool Valid(FieldKey key)
{
    return key.module && key.field;
}

FieldValue Get(const Fields& fields, FieldKey key)
{
    const auto it = fields.find(key);
    return it == fields.end() ? FieldValue{} : it->second;
}

// 重新按当前目标与证据计算。可选扩展只保留在清单中，不能自动成为写操作。
HRESULT Validate(ChangeJournal::Modules modules, ChangeJournal::Probes probes, uint64_t revision, Json& plan)
{
    if (modules.empty() || modules.size() > 64 || revision == UINT64_MAX)
        return E_INVALIDARG;
    std::set<FieldKey> seen;
    for (const auto& module : modules)
    {
        const auto& p = module.profile;
        const auto& t = module.target;
        RETURN_IF_FAILED(settings::CheckProfileCommit(p, settings::kProfileSchema, revision, t, module.known, probes));
        if (module.fields.empty())
            return E_INVALIDARG;
        for (const auto field : module.fields)
        {
            if (!p.optionalFields.contains(field) || !seen.insert({p.module, p.display, field}).second ||
                seen.size() > 1024)
                return E_INVALIDARG;
        }
        const auto bytes = settings::SerializeProfile(p);
        RETURN_IF_FAILED(bytes.Error());
        plan.push_back(Json::array({Json::binary(bytes.Value()), module.fields, t.build, t.buildRevision,
                                    t.architecture, t.view, t.adapterVersion, module.known}));
    }
    return S_OK;
}
} // namespace

struct ChangeJournal::Session
{
    File& journal;
    File& values;
    State state;
    Fields fields;

    HRESULT Read()
    {
        RETURN_IF_FAILED(Load(journal, "journal", state));
        if (state.action < Action::Idle || state.action > Action::Uninstall || state.confirmed > state.pending.size() ||
            (state.action == Action::Applying) != !state.pending.empty() ||
            (state.undoId != 0) != !state.undo.empty() || (state.action == Action::Undo && !state.undoId))
            return kInvalid;
        for (const auto& step : state.pending)
            if (!Valid(step.key) || !state.lastId || step.target.owner != state.lastId)
                return kInvalid;
        RETURN_IF_FAILED(Load(values, "fields", fields));
        // 日志丢失或回到旧版本时，不能重用遗留字段的事务号。
        for (const auto& [key, value] : fields)
            if (!Valid(key) || !value.present || value.owner > state.lastId)
                return kInvalid;
        return S_OK;
    }

    HRESULT Persist() const
    {
        return Save(journal, "journal", state);
    }

    HRESULT Check(uint64_t id, Modules modules, Probes probes, Json& plan) const
    {
        if (state.action != Action::Idle)
            return kBusy;
        if (!id || id <= state.lastId)
            return kConflict;
        return Validate(modules, probes, state.revision, plan);
    }

    HRESULT Begin(uint64_t id, Modules modules, Probes probes)
    {
        Json plan;
        RETURN_IF_FAILED(Check(id, modules, probes, plan));
        state.plan = std::move(plan);
        for (const auto& module : modules)
        {
            const auto& p = module.profile;
            for (const auto field : module.fields)
            {
                const FieldKey key{p.module, p.display, field};
                auto original = Get(fields, key);
                const auto& bytes = p.optionalFields.at(field);
                // 已经相同的值不产生所有权，卸载不能撤销用户自己的设置。
                if (!original.present || original.bytes != bytes)
                    state.pending.push_back({key, std::move(original), {true, bytes, id}});
            }
        }
        if (state.pending.empty())
            return S_FALSE;
        state.action = Action::Applying;
        state.lastId = id;
        return Persist();
    }

    HRESULT Apply(Receipt& receipt)
    {
        if (state.confirmed == state.pending.size())
            return HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS);
        const auto& step = state.pending.at(state.confirmed);
        receipt = {state.lastId, state.confirmed + 1};
        const auto current = Get(fields, step.key);
        if (current == step.target)
            return S_FALSE;
        if (current != step.original)
            return kConflict;
        fields[step.key] = step.target;
        return Save(values, "fields", fields);
    }

    HRESULT Confirm(uint32_t step)
    {
        if (!step || step > state.pending.size() || step > state.confirmed + 1)
            return kConflict;
        if (step <= state.confirmed)
            return S_FALSE;
        const auto& change = state.pending.at(step - 1);
        if (Get(fields, change.key) != change.target)
            return kConflict;
        state.confirmed = step;
        return Persist();
    }

    void ClearPending()
    {
        state.pending.clear();
        state.plan = nullptr;
        state.confirmed = 0;
        state.action = Action::Idle;
    }

    HRESULT Publish(Modules modules, Probes probes)
    {
        if (state.confirmed != state.pending.size())
            return HRESULT_FROM_WIN32(ERROR_IO_INCOMPLETE);
        Json plan;
        RETURN_IF_FAILED(Validate(modules, probes, state.revision, plan));
        if (plan != state.plan)
            return kConflict;
        for (const auto& module : modules)
        {
            const auto& p = module.profile;
            for (const auto field : module.fields)
            {
                const auto value = Get(fields, {p.module, p.display, field});
                if (!value.present || value.bytes != p.optionalFields.at(field))
                    return kConflict;
            }
        }
        state.previous = state.owned;
        for (const auto& change : state.pending)
        {
            if (Get(fields, change.key) != change.target)
                return kConflict;
            auto owned = std::ranges::find(state.owned, change.key, &ChangeStep::key);
            auto original = change.original;
            if (owned != state.owned.end())
            {
                // 连续应用时沿用最初的用户值。若用户中途改过，以新值重新起算。
                if (owned->target == change.original)
                    original = owned->original;
                state.owned.erase(owned);
            }
            state.owned.push_back({change.key, std::move(original), change.target});
        }
        state.undo = std::move(state.pending);
        state.undoId = state.lastId;
        ++state.revision;
        ClearPending();
        return Persist();
    }

    HRESULT Restore(Action action)
    {
        if (action == Action::Idle)
            return S_FALSE;
        if (action != Action::Applying && state.revision == UINT64_MAX)
            return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        if (state.action != action)
        {
            state.action = action;
            RETURN_IF_FAILED(Persist());
        }

        const auto& steps = action == Action::Applying ? state.pending
                            : action == Action::Undo   ? state.undo
                                                       : state.owned;
        bool changed = false;
        bool conflict = false;
        for (auto it = steps.rbegin(); it != steps.rend(); ++it)
        {
            const auto current = Get(fields, it->key);
            if (current == it->original)
                continue;
            if (current != it->target)
            {
                conflict = true;
                if (std::ranges::find(state.conflicts, it->key) == state.conflicts.end())
                    state.conflicts.push_back(it->key);
                continue;
            }
            if (it->original.present)
                fields[it->key] = it->original;
            else
                fields.erase(it->key);
            changed = true;
        }
        // 整批逆序还原只替换一次。此后若日志清理失败，重放会跳过已恢复的字段。
        if (changed)
            RETURN_IF_FAILED(Save(values, "fields", fields));
        if (action != Action::Applying)
        {
            state.owned = action == Action::Undo ? std::move(state.previous) : Steps{};
            state.previous.clear();
            state.undo.clear();
            state.undoId = 0;
            ++state.revision;
        }
        ClearPending();
        RETURN_IF_FAILED(Persist());
        return conflict ? kConflict : S_OK;
    }
};

ChangeJournal::ChangeJournal(std::unique_ptr<File> journal, std::unique_ptr<File> fields) noexcept
    : m_journal(std::move(journal)), m_fields(std::move(fields))
{
}

gp::Result<std::unique_ptr<ChangeJournal>> ChangeJournal::OpenForCurrentUser() noexcept
try
{
    const auto local = base::os::GetKnownFolder(FOLDERID_LocalAppData);
    GP_RETURN_IF_FAILED_RESULT(local);
    const auto directory =
        base::os::EnsureDirectory(base::os::JoinPath(local.Value(), contracts::ids::kAppDataFolder, L"recovery"));
    GP_RETURN_IF_FAILED_RESULT(directory);
    auto journal = File::Open(directory.Value() + L"\\transactions.dat");
    GP_RETURN_IF_FAILED_RESULT(journal);
    auto fields = File::Open(directory.Value() + L"\\fields.dat");
    GP_RETURN_IF_FAILED_RESULT(fields);
    return gp::Ok(std::make_unique<ChangeJournal>(std::move(journal).Value(), std::move(fields).Value()));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}

// 每次从持锁文件重新读回。保存失败时丢弃本次内存副本，禁止误用未落盘的回执。
template <class Fn> HRESULT ChangeJournal::Run(Fn&& fn) noexcept
try
{
    std::unique_lock lock(m_mutex, std::try_to_lock);
    if (!lock)
        return kBusy;
    if (!m_journal || !m_fields)
        return E_POINTER;
    Session session{*m_journal, *m_fields, {}, {}};
    RETURN_IF_FAILED(session.Read());
    return fn(session);
}
catch (const Json::exception&)
{
    return kInvalid;
}
CATCH_RETURN()

HRESULT ChangeJournal::RecordProbes(Probes probes) noexcept
{
    return Run([&](Session& s) -> HRESULT {
        if (s.state.action != Action::Idle)
            return kBusy;
        std::set<ProbeKey> seen;
        for (const auto& probe : probes)
        {
            const auto key = Index(probe.target, probe.capability);
            if (!std::has_single_bit(probe.capability) || !seen.insert(key).second)
                return E_INVALIDARG;
            settings::ProfileV2 sample;
            sample.module = probe.target.module;
            sample.display = probe.target.display;
            sample.capabilities.optional = probe.capability;
            RETURN_IF_FAILED(settings::AssessProfile(sample, probe.target, probe.capability, {&probe, 1}).Error());
            s.state.probes[key] = {static_cast<uint64_t>(probe.outcome), probe.evidence, probe.fallback};
        }
        return probes.empty() ? S_FALSE : s.Persist();
    });
}

gp::Result<settings::CapabilityProbe> ChangeJournal::LookupProbe(const settings::ProfileTarget& target,
                                                                 uint64_t capability) noexcept
{
    settings::CapabilityProbe probe;
    const auto hr = Run([&](Session& s) -> HRESULT {
        const auto it = s.state.probes.find(Index(target, capability));
        if (it == s.state.probes.end())
            return HRESULT_FROM_WIN32(ERROR_RETRY);
        const auto& result = it->second;
        probe = {target, capability, static_cast<settings::ProbeOutcome>(result[0]), result[1], result[2]};
        return S_OK;
    });
    if (FAILED(hr))
        return gp::Fail(hr);
    return gp::Ok(probe);
}

HRESULT ChangeJournal::Preflight(uint64_t id, Modules modules, Probes probes) noexcept
{
    return Run([&](Session& s) {
        Json plan;
        return s.Check(id, modules, probes, plan);
    });
}

HRESULT ChangeJournal::Begin(uint64_t id, Modules modules, Probes probes) noexcept
{
    return Run([&](Session& s) {
        const auto hr = s.Begin(id, modules, probes);
        if (hr == S_OK)
            m_active = id;
        return hr;
    });
}

HRESULT ChangeJournal::Execute(uint64_t id, Modules modules, Probes probes) noexcept
{
    auto hr = Begin(id, modules, probes);
    if (hr != S_OK)
        return hr;
    for (;;)
    {
        const auto receipt = ApplyNext(id);
        if (receipt.Failed())
        {
            hr = receipt.Error();
            if (hr == HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS))
                hr = Commit(id, modules, probes);
            break;
        }
        hr = Acknowledge(receipt.Value());
        if (FAILED(hr))
            break;
    }
    if (FAILED(hr))
    {
        // 清理也失败时优先报告恢复障碍，待处理日志仍可由新进程接管。
        const auto recovery = Cancel(id);
        if (FAILED(recovery))
            return recovery;
    }
    return hr;
}

gp::Result<Receipt> ChangeJournal::ApplyNext(uint64_t id) noexcept
{
    Receipt receipt;
    const auto hr = Run([&](Session& s) {
        if (!id || id != m_active || id != s.state.lastId || s.state.action != Action::Applying)
            return kConflict;
        return s.Apply(receipt);
    });
    if (FAILED(hr))
        return gp::Fail(hr);
    return gp::Ok(receipt);
}

HRESULT ChangeJournal::Acknowledge(Receipt receipt) noexcept
{
    return Run([&](Session& s) {
        if (!receipt.transaction || receipt.transaction != m_active || receipt.transaction != s.state.lastId ||
            s.state.action != Action::Applying)
            return kConflict;
        return s.Confirm(receipt.step);
    });
}

HRESULT ChangeJournal::Commit(uint64_t id, Modules modules, Probes probes) noexcept
{
    return Run([&](Session& s) {
        if (!id || id != m_active || id != s.state.lastId || s.state.action != Action::Applying)
            return kConflict;
        const auto hr = s.Publish(modules, probes);
        if (SUCCEEDED(hr))
            m_active = 0;
        return hr;
    });
}

HRESULT ChangeJournal::Cancel(uint64_t id) noexcept
{
    return Run([&](Session& s) {
        if (!id || id != s.state.lastId || s.state.action != Action::Applying)
            return kConflict;
        m_active = 0;
        return s.Restore(Action::Applying);
    });
}

HRESULT ChangeJournal::Rollback(uint64_t id, uint64_t revision) noexcept
{
    return Run([&](Session& s) {
        if (s.state.action != Action::Idle)
            return kBusy;
        if (!id || id != s.state.undoId || revision != s.state.revision)
            return kConflict;
        return s.Restore(Action::Undo);
    });
}

HRESULT ChangeJournal::Recover() noexcept
{
    return Run([&](Session& s) {
        m_active = 0;
        return s.Restore(s.state.action);
    });
}

HRESULT ChangeJournal::RestoreBeforeUninstall() noexcept
{
    return Run([&](Session& s) -> HRESULT {
        m_active = 0;
        const auto hr = s.Restore(s.state.action);
        if (FAILED(hr) && hr != kConflict)
            return hr;
        if (s.state.owned.empty())
            return hr;
        RETURN_IF_FAILED(s.Restore(Action::Uninstall));
        return hr == kConflict ? hr : S_OK;
    });
}

gp::Result<JournalSnapshot> ChangeJournal::Inspect() noexcept
{
    JournalSnapshot snapshot;
    const auto hr = Run([&](Session& s) {
        const auto& state = s.state;
        snapshot = {state.revision, state.lastId,   state.undoId, state.action != Action::Idle,
                    state.owned,    state.conflicts};
        return S_OK;
    });
    if (FAILED(hr))
        return gp::Fail(hr);
    return gp::Ok(std::move(snapshot));
}

gp::Result<FieldValue> ChangeJournal::ReadField(FieldKey key) noexcept
{
    FieldValue value;
    const auto hr = Run([&](Session& s) {
        if (!Valid(key))
            return E_INVALIDARG;
        if (s.state.action != Action::Idle)
            return kBusy;
        value = Get(s.fields, key);
        return S_OK;
    });
    if (FAILED(hr))
        return gp::Fail(hr);
    return gp::Ok(std::move(value));
}

HRESULT ChangeJournal::WriteUserField(FieldKey key, std::span<const uint8_t> bytes) noexcept
{
    return Run([&](Session& s) {
        if (!Valid(key) || bytes.size() > settings::kMaxProfileBytes)
            return E_INVALIDARG;
        s.fields[key] = {true, {bytes.begin(), bytes.end()}, 0};
        return Save(s.values, "fields", s.fields);
    });
}
} // namespace gp::services::profile
