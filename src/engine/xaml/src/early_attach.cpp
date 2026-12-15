#include "early_attach.h"

#include <gp/base/log/log.h>
#include <gp/engine/hook/call_guard.h>
#include <gp/engine/hook/reentrancy.h>
#include <gp/engine/safety/guarded_call.h>

#include "../rules/early_attach.h"

#include <utility>
#include <winstring.h>

namespace gp::engine::xaml::detail
{
namespace
{
std::atomic<std::shared_ptr<EarlyAttach>> g_active;
void* g_original = nullptr;
} // namespace

EarlyAttach::EarlyAttach(Install install, Remove remove, Attach attach, std::function<void()> wake)
    : m_install(std::move(install)), m_remove(std::move(remove)), m_attach(std::move(attach)), m_wake(std::move(wake))
{
}

HRESULT EarlyAttach::OnModule(wil::unique_hmodule module) noexcept
{
    if (!module || m_phase.load() != Phase::Waiting)
    {
        return Poll(false);
    }
    m_module = std::move(module);
    std::shared_ptr<EarlyAttach> empty;
    if (!g_active.compare_exchange_strong(empty, weak_from_this().lock()))
    {
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }
    // IAT 写入后立刻可能有调用进入，包括 InstallGroup 返回之前。
    m_phase.store(Phase::Armed);
    HRESULT hr = HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    for (const auto dll : rules::kActivationImports)
    {
        const hook::IatHookSpec spec{
            rules::kActivationFunction,         m_module.get(), dll, rules::kActivationFunction,
            reinterpret_cast<void*>(&Activate), &g_original};
        hr = safety::GuardedCall("xaml.early.install", [&] { return m_install(spec); });
        if (hr == S_OK)
        {
            m_installed = true;
            return Poll(false);
        }
        if (hr != HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND))
        {
            break;
        }
    }
    Stop();
    return FAILED(hr) ? hr : E_FAIL;
}

HRESULT WINAPI EarlyAttach::Activate(HSTRING name, REFIID iid, void** factory) noexcept
{
    GP_HOOK_GUARD(kGroup);
    const hook::ReentrancyGuard depth;
    const auto original = reinterpret_cast<decltype(&::RoGetActivationFactory)>(
        ::InterlockedCompareExchangePointer(&g_original, nullptr, nullptr));
    // 事务回滚可能已经恢复了原指针槽。加载器自身的导入不在目标模块内。
    if (!original)
    {
        return ::RoGetActivationFactory(name, iid, factory);
    }
    const HRESULT hr = original(name, iid, factory);
    // 先确认工厂可用，在调用方取得工厂并创建宿主前完成挂入。保留原始返回值和输出。
    if (SUCCEEDED(hr) && !depth.IsReentrant() && name)
    {
        UINT32 length = 0;
        const auto value = ::WindowsGetStringRawBuffer(name, &length);
        if (std::wstring_view(value, length) == rules::kHostClass)
        {
            if (const auto active = g_active.load())
            {
                active->Trigger();
            }
        }
    }
    return hr;
}

void EarlyAttach::Trigger() noexcept
{
    auto expected = Phase::Armed;
    if (!m_phase.compare_exchange_strong(expected, Phase::Attaching))
    {
        return;
    }
    const auto hr = safety::GuardedCall("xaml.early.attach", m_attach);
    expected = Phase::Attaching;
    if (m_phase.compare_exchange_strong(expected, SUCCEEDED(hr) ? Phase::Attached : Phase::Fallback))
    {
        // 唤醒预建工作项，不能在守卫内卸载本组。关闭抢先时不再访问工作项。
        const std::unique_lock guard(m_mutex, std::try_to_lock);
        if (guard && m_wake)
        {
            (void)safety::GuardedCall("xaml.early.wake", m_wake);
        }
    }
}

HRESULT EarlyAttach::Poll(bool expired) noexcept
{
    auto expected = Phase::Armed;
    if (expired && m_phase.compare_exchange_strong(expected, Phase::Fallback))
    {
        Stop();
        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }
    const auto phase = m_phase.load();
    if (phase == Phase::Waiting || phase == Phase::Armed || phase == Phase::Attaching)
    {
        return E_PENDING;
    }
    Stop();
    return phase == Phase::Attached ? S_OK : E_FAIL;
}

void EarlyAttach::Stop() noexcept
{
    if (m_phase.exchange(Phase::Stopped) == Phase::Stopped)
    {
        return;
    }
    {
        const std::lock_guard guard(m_mutex);
        m_wake = {};
    }
    auto self = weak_from_this().lock();
    g_active.compare_exchange_strong(self, {});
    if (m_installed)
    {
        const HRESULT hr = safety::GuardedCall("xaml.early.remove", m_remove);
        if (FAILED(hr))
        {
            // 入口可能仍指向本 DLL。保留模块引用及静态原函数槽，后续调用仅透传。
            if (hr != HRESULT_FROM_WIN32(ERROR_TIMEOUT))
            {
                (void)m_module.release();
            }
            GP_LOG_WARN("xaml", "early hook removal failed: 0x{:08X}", static_cast<DWORD>(hr));
        }
    }
}
} // namespace gp::engine::xaml::detail
