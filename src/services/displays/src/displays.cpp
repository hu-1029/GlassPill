#include "normalize.h"

#include <wil/result.h>

#include <algorithm>
#include <mutex>

namespace gp::services::displays
{
using namespace ipc;

gp::Result<uint64_t> detail::DeviceKey(std::span<const uint8_t> edid) noexcept
{
    constexpr std::array<uint8_t, 8> header{0, 255, 255, 255, 255, 255, 255, 0};
    if (edid.size() < 128 || !std::equal(header.begin(), header.end(), edid.begin()))
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    unsigned sum = 0;
    for (auto b : edid.first(128))
        sum += b;
    if (sum % 256)
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_CRC));
    // 厂商、型号和数值序列号按原始字节一一映射。无序列号时绝不退到端口或型号。
    uint64_t key = 0;
    for (auto b : edid.subspan(8, 8))
        key = (key << 8) | b;
    const auto serial = static_cast<uint32_t>(key);
    if (!(key >> 48) || !serial || serial == UINT32_MAX)
        return gp::Fail(kDisplayUnsupported);
    return key;
}

HRESULT detail::Normalize(DisplaySnapshot& s, std::set<uint64_t>& conflicts) noexcept
try
{
    if (s.status != S_OK)
        return FAILED(s.status) ? s.status : E_INVALIDARG;
    if (!s.count || s.count > s.targets.size())
        return E_INVALIDARG;
    std::array<bool, 32> ambiguous{};
    for (uint32_t i = 0; i < s.count; ++i)
    {
        auto& t = s.targets[i];
        if (t.source[31])
            return E_INVALIDARG;
        for (auto& ch : t.source)
        {
            if (!ch)
                break;
            if (ch >= L'a' && ch <= L'z')
                ch = static_cast<wchar_t>(ch - L'a' + L'A');
        }
        for (uint32_t j = 0; j < i; ++j)
        {
            const auto& other = s.targets[j];
            // 同序列号出现两次后，即使拔掉其中一台，本会话也不能自动恢复该键。
            if (t.key && t.key == other.key)
                conflicts.insert(t.key);
            if (std::wstring_view(t.source) == other.source)
                ambiguous[i] = ambiguous[j] = true;
        }
    }
    for (uint32_t i = 0; i < s.count; ++i)
    {
        auto& t = s.targets[i];
        if (ambiguous[i] || conflicts.contains(t.key))
        {
            t.key = 0;
            if (SUCCEEDED(t.identity))
                t.identity = kDisplayUnsupported;
        }
    }
    return ValidateDisplays(s);
}
CATCH_RETURN()

gp::Result<Probe> Inspect(const DisplaySnapshot& s, DisplayEpoch expected, Capability capability) noexcept
{
    using contracts::settings::ProbeOutcome;
    if (expected != s.epoch || !expected.session || !expected.generation)
        return gp::Fail(kDisplayStale);
    if (capability != Capability::Topology && capability != Capability::Binding)
        return gp::Fail(E_INVALIDARG);
    HRESULT hr = ValidateDisplays(s);
    if (hr == S_OK && capability == Capability::Binding)
    {
        for (uint32_t i = 0; i < s.count; ++i)
        {
            const auto status = s.targets[i].identity;
            if (FAILED(status))
                hr = status;
            if (FAILED(hr) && hr != kDisplayUnsupported)
                break;
        }
    }
    const auto outcome = hr == S_OK ? ProbeOutcome::Verified
                                    : (hr == kDisplayUnsupported ? ProbeOutcome::Unsupported : ProbeOutcome::Failed);
    return Probe{s.epoch, s.build, s.revision, s.architecture, capability, outcome, hr};
}

struct Publisher::Impl
{
    DisplaySection section;
    Capture capture = nullptr;
    DisplayEpoch epoch;
    std::set<uint64_t> conflicts;
    std::mutex mutex;
    PTP_WORK work = nullptr;
    bool scheduled = false;
    bool stopping = false;

    void Request(bool stop) noexcept
    {
        std::lock_guard guard(mutex);
        stopping = stop;
        ++epoch.generation;
        DisplaySnapshot revoked{};
        revoked.epoch = epoch;
        revoked.status = stop ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : E_PENDING;
        section.Get()->Write(revoked);
        if (!stop && !scheduled)
        {
            scheduled = true;
            SubmitThreadpoolWork(work);
        }
    }

    static void CALLBACK Run(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) noexcept
    {
        auto& self = *static_cast<Impl*>(context);
        std::unique_lock guard(self.mutex);
        while (!self.stopping)
        {
            const auto requested = self.epoch;
            guard.unlock();
            auto sample = self.capture(requested);
            guard.lock();
            if (self.stopping || requested != self.epoch)
                continue;
            const auto hr = sample.epoch == requested ? detail::Normalize(sample, self.conflicts) : kDisplayStale;
            if (FAILED(hr))
            {
                sample.epoch = requested;
                sample.status = hr;
                sample.count = 0;
                sample.targets = {};
            }
            self.section.Get()->Write(sample);
            break;
        }
        self.scheduled = false;
    }
};

Publisher::Publisher() noexcept = default;
Publisher::~Publisher() noexcept
{
    Stop();
}

HRESULT Publisher::Start(uint64_t session, Capture capture, std::wstring_view name) noexcept
try
{
    if (!session || m_impl)
        return E_INVALIDARG;
    auto impl = std::make_unique<Impl>();
    auto section = DisplaySection::CreateOrOpen(name, kDisplayMagic, kDisplayVersion);
    if (!section)
        return section.Error();
    impl->section = std::move(section).Value();
    impl->epoch.session = session;
    impl->epoch.generation = m_lastGeneration;
    impl->capture = capture ? capture : detail::CaptureDesktop;
    impl->work = CreateThreadpoolWork(Impl::Run, impl.get(), nullptr);
    if (!impl->work)
        return HRESULT_FROM_WIN32(GetLastError());
    m_impl = std::move(impl);
    Refresh();
    return S_OK;
}
CATCH_RETURN()

void Publisher::Refresh() noexcept
{
    if (m_impl)
        m_impl->Request(false);
}

void Publisher::Stop() noexcept
{
    if (!m_impl)
        return;
    m_impl->Request(true);
    WaitForThreadpoolWorkCallbacks(m_impl->work, TRUE);
    CloseThreadpoolWork(m_impl->work);
    // 同一宿主重新启用时也不得重发已撤销的世代。
    m_lastGeneration = m_impl->epoch.generation;
    m_impl.reset();
}
} // namespace gp::services::displays
