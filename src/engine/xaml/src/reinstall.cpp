#include "reinstall.h"

#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/safety/guarded_call.h>

#include "property_writer.h"
#include "tree_session.h"

#include <wil/resource.h>
#include <wil/result.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Xaml.Hosting.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <roapi.h>
#include <tlhelp32.h>
#include <vector>
#include <winstring.h>
#include <xamlom.h>

namespace gp::engine::xaml::detail
{
namespace
{
namespace x = winrt::Windows::UI::Xaml;
using Island = x::Hosting::DesktopWindowXamlSource;
// 只保存当前 UI 线程上的弱引用。独立卸载仍撤销所有通知，关闭窗口后不会延长其生命周期。
thread_local std::vector<winrt::weak_ref<Island>> islands;
using Roots = winrt::Windows::Foundation::Collections::IVectorView<x::XamlRoot>;
using Queue = winrt::Windows::System::DispatcherQueue;
std::mutex queueMutex;
std::vector<winrt::weak_ref<Queue>> knownQueues;

// 仅接受与已核对的系统符号完全一致的接口实现。未识别的系统上不调用私有方法。
struct __declspec(uuid("91BE536B-9599-428B-9A72-0618F28019E8")) ThreadFactory : ::IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetForCurrentThread(IUnknown** hooks) noexcept = 0;
};

HRESULT ReadRoots(Roots& roots)
{
#if defined(_M_X64) && !defined(_M_ARM64EC)
    const auto module = reinterpret_cast<const BYTE*>(::GetModuleHandleW(L"Windows.UI.Xaml.dll"));
    RETURN_HR_IF(E_NOTIMPL, !module);
    const auto* header =
        reinterpret_cast<const IMAGE_NT_HEADERS*>(module + reinterpret_cast<const IMAGE_DOS_HEADER*>(module)->e_lfanew);
    RETURN_HR_IF(E_NOTIMPL,
                 header->FileHeader.TimeDateStamp != 0x423bb0d2U || header->OptionalHeader.SizeOfImage != 0x111e000U);
    winrt::com_ptr<ThreadFactory> factory;
    RETURN_IF_FAILED(::RoGetActivationFactory(
        static_cast<HSTRING>(winrt::get_abi(winrt::hstring(L"Windows.UI.Xaml.DxamlCoreTestHooks"))),
        __uuidof(ThreadFactory), factory.put_void()));
    // Windows.UI.Xaml.pdb 699BB313130EC7AC1B03963AF9ACF5611。先比对函数地址，绝不调用未知槽位。
    const auto methods = *reinterpret_cast<const BYTE* const* const*>(factory.get());
    RETURN_HR_IF(E_NOTIMPL, reinterpret_cast<const BYTE*>(methods) != module + 0xe666f8);
    RETURN_HR_IF(E_NOTIMPL, methods[6] != module + 0xaad4f0);
    winrt::com_ptr<IUnknown> hooks;
    RETURN_IF_FAILED(factory->GetForCurrentThread(hooks.put()));
    RETURN_HR_IF(E_NOINTERFACE, !hooks);
    // 工厂返回的默认接口只标识对象，读取根节点需要单独查询内部接口。
    constexpr GUID readerId{0xf96d6d82, 0x6e05, 0x4c67, {0xbc, 0x47, 0x7c, 0xd8, 0xf7, 0xb4, 0x02, 0x97}};
    winrt::com_ptr<IUnknown> reader;
    RETURN_IF_FAILED(hooks->QueryInterface(readerId, reader.put_void()));
    const auto slots = *reinterpret_cast<const BYTE* const* const*>(reader.get());
    RETURN_HR_IF(E_NOTIMPL, reinterpret_cast<const BYTE*>(slots) != module + 0xe47750);
    RETURN_HR_IF(E_NOTIMPL, slots[138] != module + 0x8ffcf0);
    using Read = void(STDMETHODCALLTYPE*)(IUnknown*, void**);
    reinterpret_cast<Read>(const_cast<BYTE*>(slots[138]))(reader.get(), winrt::put_abi(roots));
    return roots ? S_OK : E_FAIL;
#else
    (void)roots;
    return E_NOTIMPL;
#endif
}

std::atomic<ElementHandle> nextElement{1};

// 只在所属线程访问现存对象。借用节点到 CaptureElementContext 返回，沿用原来的弱引用和属性还原流程。
void Walk(const std::shared_ptr<TreeSession>& session, const x::DependencyObject& item, ElementHandle parent,
          unsigned depth, unsigned& remaining)
{
    if (!item || depth > 64 || !remaining || session->Closed())
        return;
    --remaining;
    ElementNode node;
    node.parent = parent;
    node.threadId = ::GetCurrentThreadId();
    node.type = winrt::get_class_name(item).c_str();
    if (const auto framework = item.try_as<x::FrameworkElement>())
    {
        node.name = framework.Name().c_str();
    }
    const auto handle = nextElement.fetch_add(1);
    node.handle = handle;
    CaptureElementContext(node, reinterpret_cast<::IInspectable*>(winrt::get_abi(item)));
    if (session->Post(TreeChange::Kind::Add, std::move(node), {}) != S_OK)
        return;
    using Visual = x::Media::VisualTreeHelper;
    const auto count = Visual::GetChildrenCount(item);
    for (int i = 0; i < count && remaining; ++i)
    {
        Walk(session, Visual::GetChild(item, i), handle, depth + 1, remaining);
    }
}

HRESULT Replay(const std::shared_ptr<TreeSession>& session)
{
    std::vector<x::DependencyObject> contents;
    for (const auto& weak : islands)
    {
        (void)safety::GuardedCall("xaml.local.content", [&] {
            if (auto island = weak.get())
            {
                if (auto content = island.Content())
                    contents.push_back(content);
            }
        });
    }
    const bool cached = !contents.empty();
    if (!cached)
    {
        Roots roots{nullptr};
        RETURN_IF_FAILED(ReadRoots(roots));
        for (const auto& root : roots)
        {
            (void)safety::GuardedCall("xaml.local.content", [&] {
                if (auto content = root.Content())
                    contents.push_back(content);
            });
        }
    }
    unsigned remaining = 4096;
    for (auto& content : contents)
    {
        (void)safety::GuardedCall("xaml.local.root", [&] {
            // 从内容开始，避免走入同线程的弹窗层或已脱离的诊断根。
            runtime::MarkStartup(runtime::StartupEvent::FirstAdd);
            Walk(session, content, 0, 0, remaining);
        });
    }
    GP_LOG_INFO("xaml", "local replay: roots={} nodes={} cached={}", contents.size(), 4096U - remaining, cached);
    return remaining == 4096 ? HRESULT_FROM_WIN32(ERROR_NOT_FOUND) : S_OK;
}

} // namespace

void RememberIsland(::IInspectable* target) noexcept
{
    (void)safety::GuardedCall("xaml.island.remember", [&] {
        winrt::Windows::Foundation::IInspectable object{nullptr};
        winrt::copy_from_abi(object, target);
        if (auto island = object.try_as<Island>())
        {
            if (const auto queue = Queue::GetForCurrentThread())
            {
                const std::lock_guard lock(queueMutex);
                std::erase_if(knownQueues, [](const auto& weak) { return !weak.get(); });
                if (knownQueues.size() < 16 && std::none_of(knownQueues.begin(), knownQueues.end(),
                                                            [&](const auto& weak) { return weak.get() == queue; }))
                    knownQueues.push_back(winrt::make_weak(queue));
            }
            std::erase_if(islands, [](const auto& weak) { return !weak.get(); });
            if (islands.size() < 32 &&
                std::none_of(islands.begin(), islands.end(), [&](const auto& weak) { return weak.get() == island; }))
                islands.push_back(winrt::make_weak(island));
        }
    });
}

bool IsLoaderImage(std::wstring_view name) noexcept
{
    constexpr std::wstring_view prefix = L"GlassLoader.";
    return name.size() >= prefix.size() + 3 && base::core::EqualsIgnoreCase(name.substr(0, prefix.size()), prefix) &&
           base::core::EqualsIgnoreCase(name.substr(name.size() - 4), L".dll");
}

bool NeedsLocalReplay() noexcept
{
    static std::atomic<bool> attempted{false};
    if (attempted.exchange(true))
        return true;
    const auto self = base::os::GetCurrentModule();
    wil::unique_hfile snapshot(::CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, ::GetCurrentProcessId()));
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!snapshot || !::Module32FirstW(snapshot.get(), &entry))
        return true;
    do
    {
        if (entry.hModule != self && IsLoaderImage(entry.szModule))
            return true;
    } while (::Module32NextW(snapshot.get(), &entry));
    return false;
}

HRESULT ReplayCurrentRoots(const std::shared_ptr<TreeSession>& session, IXamlDiagnostics* diagnostics) noexcept
{
    return safety::GuardedCall("xaml.reinstall", [&]() -> HRESULT {
        // 只用 XAML 自身的调度器。回调不延长会话寿命，卸载后排队的旧请求直接丢弃。
        const auto replay = [weak = std::weak_ptr<TreeSession>(session)]() noexcept {
            if (const auto active = weak.lock(); active && !active->Closed())
            {
                const auto hr = safety::GuardedCall("xaml.local.read", [&] { return Replay(active); });
                active->MarkAdvised(hr);
                if (FAILED(hr))
                {
                    GP_LOG_WARN("xaml", "local replay failed: thread={} hr=0x{:08X}", ::GetCurrentThreadId(),
                                static_cast<DWORD>(hr));
                }
            }
        };
        std::vector<winrt::weak_ref<Queue>> queues;
        {
            const std::lock_guard lock(queueMutex);
            queues = knownQueues;
        }
        bool queued = false;
        for (const auto& weak : queues)
        {
            (void)safety::GuardedCall("xaml.local.queue", [&] {
                if (const auto queue = weak.get())
                    queued |= queue.TryEnqueue(replay);
            });
        }
        if (queued)
            return S_OK;

        // 旧客户端没有保存队列。兼容系统诊断接口返回的两种调度器，不向窗口发送同步消息。
        winrt::Windows::Foundation::IInspectable dispatcher{nullptr};
        RETURN_IF_FAILED(diagnostics->GetDispatcher(reinterpret_cast<::IInspectable**>(winrt::put_abi(dispatcher))));
        if (const auto queue = dispatcher.try_as<Queue>())
        {
            return queue.TryEnqueue(replay) ? S_OK : RO_E_CLOSED;
        }
        namespace core = winrt::Windows::UI::Core;
        if (const auto coreDispatcher = dispatcher.try_as<core::CoreDispatcher>())
        {
            (void)coreDispatcher.RunAsync(core::CoreDispatcherPriority::Normal, replay);
            return S_OK;
        }
        return E_NOINTERFACE;
    });
}
} // namespace gp::engine::xaml::detail
