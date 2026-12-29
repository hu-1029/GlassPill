#include <gp/services/catalog/catalog.h>

#include <wil/result.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <list>
#include <map>
#include <mutex>
#include <thread>

namespace gp::services::catalog
{
namespace
{
using namespace ipc;
using namespace std::chrono_literals;
constexpr auto kInvalid = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
constexpr auto kCancelled = HRESULT_FROM_WIN32(ERROR_CANCELLED);
constexpr size_t kQueueLimit = 1024;

struct Directory
{
    Snapshot snapshot;
    std::map<std::pair<CatalogOrigin, std::wstring>, uint64_t> ids;
    std::map<uint64_t, SourceItem> sources;
};

struct Slot
{
    CatalogKind kind;
    HRESULT capability = E_FAIL;
    HRESULT status = E_PENDING;
    uint64_t generation = 1;
    bool dirty = true;
    std::shared_ptr<const Directory> current;
};

struct Job
{
    CatalogIconKey key;
    std::promise<gp::Result<Image>> result;
    IconTicket ticket = result.get_future().share();
};

struct Cached
{
    IconTicket ticket;
    size_t bytes;
    std::list<CatalogIconKey>::iterator position;
};

HRESULT CapabilityStatus(const settings::ProfileAssessment& assessment, Capability bit)
{
    if (assessment.verified & bit)
        return S_OK;
    return HRESULT_FROM_WIN32((assessment.unsupported & bit) ? ERROR_NOT_SUPPORTED : ERROR_RETRY);
}
} // namespace

struct Catalog::Impl
{
    Options options;
    std::map<uint64_t, settings::CapabilityProbe> probes;
    std::unique_ptr<Source> source;
    HRESULT icons = E_FAIL;
    HRESULT launch = E_FAIL;
    uint64_t lastRequest = 0;
    std::array<Slot, 2> slots{{{CatalogKind::Applications}, {CatalogKind::Desktop}}};
    uint64_t nextId = 1;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::shared_ptr<Job>> queue;
    std::map<CatalogIconKey, IconTicket> pending;
    std::map<CatalogIconKey, Cached> cache;
    std::list<CatalogIconKey> recent;
    size_t bytes = 0;
    bool subscribed = false;
    std::stop_source stop;
    std::thread scanner;
    std::thread decoder;

    ~Impl()
    {
        if (subscribed)
            source->Unsubscribe();
        stop.request_stop();
        {
            std::lock_guard lock(mutex);
            for (auto& job : queue)
                job->result.set_value(gp::Fail(kCancelled));
            queue.clear();
        }
        wake.notify_all();
        if (scanner.joinable())
            scanner.join();
        if (decoder.joinable())
            decoder.join();
    }

    Slot* Find(CatalogKind kind) noexcept
    {
        for (auto& slot : slots)
            if (slot.kind == kind)
                return &slot;
        return nullptr;
    }

    HRESULT Resolve(const CatalogRef& ref, const SourceItem*& item) noexcept
    {
        if (ref.version != kCatalogVersion || ref.session != options.session)
            return E_ACCESSDENIED;
        const auto slot = Find(ref.kind);
        if (!slot || slot->generation != ref.generation || slot->status != S_OK)
            return kStaleCatalog;
        const auto it = slot->current->sources.find(ref.target);
        if (it == slot->current->sources.end())
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        item = &it->second;
        return item->availability;
    }

    HRESULT Build(CatalogKind kind, uint64_t generation, const Directory* previous,
                  std::shared_ptr<Directory>& result) noexcept
    try
    {
        std::vector<SourceItem> items;
        const auto hr = source->Enumerate(kind, stop.get_token(), items);
        if (hr != S_OK)
            return FAILED(hr) ? hr : kInvalid;
        result = std::make_shared<Directory>();
        auto snapshot = std::make_shared<CatalogSnapshot>();
        *snapshot = {kCatalogVersion, kind, options.session, generation, {}};
        snapshot->entries.reserve(items.size());
        for (auto& item : items)
        {
            const auto origin = item.origin;
            const bool application = origin == CatalogOrigin::Application || origin == CatalogOrigin::Packaged;
            if (origin < CatalogOrigin::Application || origin > CatalogOrigin::Virtual ||
                application != (kind == CatalogKind::Applications) || item.identity.empty() ||
                item.displayName.empty() || item.displayName.find_first_of(L"\\/") != std::wstring::npos ||
                item.displayName.find(L'\0') != std::wstring::npos ||
                (SUCCEEDED(item.availability) && (item.availability != S_OK || item.locator.empty())))
                return kInvalid;
            auto [pos, inserted] = result->ids.try_emplace(std::pair{origin, item.identity}, 0);
            if (!inserted)
                continue;
            if (previous)
            {
                const auto old = previous->ids.find(pos->first);
                if (old != previous->ids.end())
                    pos->second = old->second;
            }
            if (!pos->second)
                pos->second = nextId++;
            const CatalogRef ref{options.session, generation, pos->second, kind};
            snapshot->entries.push_back({ref, origin, item.displayName, item.availability});
            result->sources.emplace(ref.target, std::move(item));
        }
        result->snapshot = std::move(snapshot);
        return S_OK;
    }
    CATCH_RETURN()

    void Scan() noexcept
    {
        // 变更合并有固定上限，避免连续安装时一直推迟刷新。
        std::unique_lock lock(mutex);
        while (!stop.stop_requested())
        {
            wake.wait(lock, [&] { return stop.stop_requested() || slots[0].dirty || slots[1].dirty; });
            if (slots[0].generation > 1 || slots[1].generation > 1)
                wake.wait_for(lock, 75ms, [&] { return stop.stop_requested(); });
            for (auto& slot : slots)
            {
                if (stop.stop_requested())
                    return;
                if (!slot.dirty)
                    continue;
                slot.dirty = false;
                const auto generation = slot.generation;
                lock.unlock();
                std::shared_ptr<Directory> result;
                const auto hr = Build(slot.kind, generation, slot.current.get(), result);
                lock.lock();
                if (stop.stop_requested() || generation != slot.generation)
                    continue;
                slot.status = hr;
                if (hr == S_OK)
                    slot.current = std::move(result);
                lock.unlock();
                if (options.changed)
                {
                    try
                    {
                        options.changed(slot.kind, hr);
                    }
                    catch (...)
                    {
                        LOG_CAUGHT_EXCEPTION();
                    }
                }
                lock.lock();
            }
        }
    }

    void Remove(std::map<CatalogIconKey, Cached>::iterator it)
    {
        bytes -= it->second.bytes;
        recent.erase(it->second.position);
        cache.erase(it);
    }

    HRESULT Store(const Job& job, size_t size) noexcept
    try
    {
        if (size > options.iconBytes)
            return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        while (bytes > options.iconBytes - size)
            Remove(cache.find(recent.back()));
        recent.push_front(job.key);
        try
        {
            cache.emplace(job.key, Cached{job.ticket, size, recent.begin()});
        }
        catch (...)
        {
            recent.pop_front();
            throw;
        }
        bytes += size;
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT Load(const SourceItem& item, uint32_t pixels, Image& image) noexcept
    try
    {
        auto data = std::make_shared<CatalogIcon>();
        const auto hr = source->Decode(item, pixels, *data);
        if (FAILED(hr))
            return hr;
        if (hr != S_OK || !data->width || !data->height || data->width > pixels || data->height > pixels ||
            data->bgra.size() != data->width * data->height * 4U)
            return kInvalid;
        image = std::move(data);
        return S_OK;
    }
    CATCH_RETURN()

    void Decode() noexcept
    {
        std::unique_lock lock(mutex);
        while (!stop.stop_requested())
        {
            wake.wait(lock, [&] { return stop.stop_requested() || !queue.empty(); });
            if (stop.stop_requested())
                return;
            auto job = std::move(queue.front());
            queue.pop_front();
            const auto& ref = job->key.item;
            const SourceItem* item = nullptr;
            auto hr = Resolve(ref, item);
            Image image;
            if (hr == S_OK)
            {
                // 保活私有条目，解码期间目录可以独立发布、删除或改名。
                const auto owner = Find(ref.kind)->current;
                lock.unlock();
                hr = Load(*item, job->key.pixels, image);
                lock.lock();
                if (stop.stop_requested())
                    hr = kCancelled;
                else if (Resolve(ref, item) != S_OK)
                    hr = kStaleCatalog;
                else if (hr == S_OK)
                    hr = Store(*job, image->bgra.capacity());
            }
            pending.erase(job->key);
            if (hr == S_OK)
                job->result.set_value(std::move(image));
            else
                job->result.set_value(gp::Fail(hr));
        }
    }
};

Catalog::Catalog(std::unique_ptr<Impl> impl) noexcept : m_impl(std::move(impl)) {}
Catalog::~Catalog() = default;

gp::Result<std::unique_ptr<Catalog>> Catalog::Start(std::unique_ptr<Source> source, Options options,
                                                    std::span<const settings::CapabilityProbe> probes) noexcept
try
{
    const auto& target = options.target;
    if (!source || !options.session || !options.iconBytes || target.module != kCatalogModule ||
        target.adapterVersion != kAdapterVersion)
        return gp::Fail(E_INVALIDARG);
    settings::ProfileV2 profile;
    profile.module = target.module;
    profile.display = target.display;
    profile.capabilities.optional = Applications | Desktop | Icons | Launch;
    const auto checked = settings::AssessProfile(profile, target, profile.capabilities.optional, probes);
    if (!checked)
        return gp::Fail(checked.Error());
    auto state = std::make_unique<Impl>();
    state->source = std::move(source);
    for (const auto& probe : probes)
        if (probe.target == target && (probe.capability & profile.capabilities.optional))
            state->probes.emplace(probe.capability, probe);
    state->options = std::move(options);
    state->icons = CapabilityStatus(checked.Value(), Icons);
    state->launch = CapabilityStatus(checked.Value(), Launch);
    for (auto& slot : state->slots)
    {
        slot.capability =
            CapabilityStatus(checked.Value(), slot.kind == CatalogKind::Applications ? Applications : Desktop);
        slot.dirty = slot.capability == S_OK;
        if (!slot.dirty)
            slot.status = slot.capability;
    }
    if (!state->slots[0].dirty && !state->slots[1].dirty)
        return gp::Fail(((checked.Value().failed | checked.Value().unprobed) & (Applications | Desktop)) != 0
                            ? HRESULT_FROM_WIN32(ERROR_RETRY)
                            : HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    const auto hr = state->source->Subscribe(checked.Value().verified);
    if (hr != S_OK)
        return gp::Fail(hr);
    state->subscribed = true;
    if (state->icons == S_OK)
        state->decoder = std::thread(&Impl::Decode, state.get());
    state->scanner = std::thread(&Impl::Scan, state.get());
    return gp::Ok(std::make_unique<Catalog>(std::move(state)));
}
catch (...)
{
    return gp::Fail(wil::ResultFromCaughtException());
}

HRESULT Catalog::Refresh(CatalogKind kind) noexcept
{
    auto& state = *m_impl;
    std::lock_guard lock(state.mutex);
    auto slot = state.Find(kind);
    if (!slot)
        return E_INVALIDARG;
    if (slot->capability != S_OK)
        return slot->capability;
    if (slot->dirty)
        return S_FALSE;
    ++slot->generation;
    slot->status = E_PENDING;
    slot->dirty = true;
    for (auto it = state.cache.begin(); it != state.cache.end();)
    {
        if (it->first.item.kind == kind)
            state.Remove(it++);
        else
            ++it;
    }
    state.wake.notify_all();
    return S_OK;
}

gp::Result<Snapshot> Catalog::Read(CatalogKind kind) const noexcept
{
    std::lock_guard lock(m_impl->mutex);
    const auto slot = m_impl->Find(kind);
    if (!slot)
        return gp::Fail(E_INVALIDARG);
    if (slot->status != S_OK)
        return gp::Fail(slot->status);
    return gp::Ok(slot->current->snapshot);
}

gp::Result<IconTicket> Catalog::Request(CatalogIconKey key) noexcept
try
{
    auto& state = *m_impl;
    std::lock_guard lock(state.mutex);
    if (!key.pixels || key.pixels > kMaxIconPixels)
        return gp::Fail(E_INVALIDARG);
    if (state.icons != S_OK)
        return gp::Fail(state.icons);
    const SourceItem* item = nullptr;
    const auto hr = state.Resolve(key.item, item);
    if (hr != S_OK)
        return gp::Fail(hr);
    if (const auto hit = state.cache.find(key); hit != state.cache.end())
    {
        state.recent.splice(state.recent.begin(), state.recent, hit->second.position);
        return gp::Ok(hit->second.ticket);
    }
    if (const auto it = state.pending.find(key); it != state.pending.end())
        return gp::Ok(it->second);
    if (state.pending.size() >= kQueueLimit)
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto job = std::make_shared<Job>();
    job->key = key;
    state.pending.emplace(key, job->ticket);
    try
    {
        state.queue.push_back(job);
    }
    catch (...)
    {
        state.pending.erase(key);
        throw;
    }
    state.wake.notify_all();
    return gp::Ok(job->ticket);
}
catch (...)
{
    return gp::Fail(wil::ResultFromCaughtException());
}

HRESULT Catalog::Dispatch(const CatalogOpen& request, size_t received, Intent intent) noexcept
{
    auto& state = *m_impl;
    if (intent != Intent::UserAction)
        return E_ACCESSDENIED;
    RETURN_IF_FAILED(ValidateCatalogOpen(request, received, state.options.session, state.options.revision));
    if (state.launch != S_OK)
        return state.launch;
    std::unique_lock lock(state.mutex);
    if (request.requestId <= state.lastRequest)
        return kStaleCatalog;
    const SourceItem* item = nullptr;
    RETURN_IF_FAILED(state.Resolve(request.item, item));
    state.lastRequest = request.requestId;
    const auto owner = state.Find(request.item.kind)->current;
    lock.unlock();
    return state.source->Open(*item);
}

gp::Result<settings::CapabilityProbe> Catalog::LookupProbe(const settings::ProfileTarget& target,
                                                           Capability bit) const noexcept
{
    const auto it = m_impl->probes.find(bit);
    if (it == m_impl->probes.end() || target != it->second.target)
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_RETRY));
    return gp::Ok(it->second);
}

gp::Result<size_t> Catalog::CachedBytes() const noexcept
{
    std::lock_guard lock(m_impl->mutex);
    return gp::Ok(m_impl->bytes);
}
} // namespace gp::services::catalog
