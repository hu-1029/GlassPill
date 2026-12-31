#include "tree_relay.h"

#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/xaml/element_mirror.h>

#include <wil/resource.h>
#include <wil/result.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.System.Threading.h>
#include <winrt/Windows.System.h>

#include <chrono>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <weakreference.h>

namespace gp::engine::xaml::detail
{
namespace
{
using winrt::Windows::ApplicationModel::Core::CoreApplication;
using winrt::Windows::System::DispatcherQueue;
using winrt::Windows::System::Threading::ThreadPoolTimer;

// 仅在两个版本交接期间放入进程内属性集。不跨 DLL 传 STL、引擎对象或裸地址。
constexpr wchar_t kTransferKey[] = L"GlassPill.VisualTree.{97A5EC2B-8A11-4F31-AD14-9FB96BA227AB}";

using WeakTarget = winrt::com_ptr<IWeakReference>;

HRESULT Deliver(IVisualTreeServiceCallback* sink, ParentChildRelation relation, VisualElement element,
                VisualMutationType mutation, ::IInspectable* target)
{
    if (target && mutation == VisualMutationType::Add)
    {
        winrt::com_ptr<IElementSink> receiver;
        if (SUCCEEDED(sink->QueryInterface(IID_PPV_ARGS(receiver.put()))))
        {
            return receiver->OnAdd(relation, element, target);
        }
    }
    return sink->OnVisualTreeChange(relation, element, mutation);
}

struct Queue
{
    DispatcherQueue dispatcher{nullptr};
    bool pending = false;
};

struct TreeRelay
    : winrt::implements<TreeRelay, ITreeRelay, IVisualTreeServiceCallback2, winrt::Windows::Foundation::IClosable>
{
    TreeRelay(Subscription unadvise, IVisualTreeServiceCallback* sink, ResolveTarget resolve,
              std::chrono::milliseconds expiry)
        : m_unadvise(std::move(unadvise)), m_expiry(expiry), m_resolve(std::move(resolve))
    {
        m_sink.copy_from(sink);
    }

    HRESULT STDMETHODCALLTYPE OnVisualTreeChange(ParentChildRelation relation, VisualElement element,
                                                 VisualMutationType mutation) noexcept override
    {
        // 只保留树结构、名称和所属队列，不保留 XAML 对象。交接时继续记录增量。
        return safety::GuardedCall("xaml.relay.change", [&]() -> HRESULT {
            const DWORD id = ::GetCurrentThreadId();
            const auto handle = element.Handle ? element.Handle : relation.Child;
            const auto queue = DispatcherQueue::GetForCurrentThread();
            // 诊断端重新连接会使上一轮的句柄失效。只在通知所在的 UI 线程解析一次。
            winrt::com_ptr<::IInspectable> target;
            WeakTarget weak;
            if (mutation == VisualMutationType::Add && m_resolve && SUCCEEDED(m_resolve(handle, target.put())) &&
                target)
            {
                if (auto source = target.try_as<IWeakReferenceSource>())
                {
                    (void)source->GetWeakReference(weak.put());
                }
            }
            winrt::com_ptr<IVisualTreeServiceCallback> sink;
            {
                const std::lock_guard lock(m_mutex);
                if (!m_unadvise)
                {
                    return S_OK;
                }
                auto& entry = m_queues[id];
                if (queue && entry.dispatcher != queue)
                {
                    entry = {queue};
                }
                if (mutation == VisualMutationType::Add)
                {
                    ElementNode node{handle};
                    node.threadId = id;
                    if (element.Type)
                    {
                        node.type.assign(element.Type, ::SysStringLen(element.Type));
                    }
                    if (element.Name)
                    {
                        node.name.assign(element.Name, ::SysStringLen(element.Name));
                    }
                    const auto index = relation.Parent ? std::optional<uint32_t>(relation.ChildIndex) : std::nullopt;
                    if (SUCCEEDED(m_tree.OnAdd(relation.Parent, std::move(node), index)))
                    {
                        m_targets.insert_or_assign(handle, std::move(weak));
                    }
                }
                else if (mutation == VisualMutationType::Remove)
                {
                    std::vector<ElementHandle> removed;
                    (void)m_tree.OnRemove(handle, &removed);
                    for (const auto child : removed)
                    {
                        m_targets.erase(child);
                    }
                }
                if (!entry.pending)
                {
                    sink = m_sink;
                }
            }
            return sink ? Deliver(sink.get(), relation, element, mutation, target.get()) : S_OK;
        });
    }

    HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) noexcept override
    {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Suspend() noexcept override
    {
        const auto hr = safety::GuardedCall("xaml.relay.suspend", [&]() -> HRESULT {
            auto properties = CoreApplication::Properties();
            RETURN_HR_IF(E_UNEXPECTED, properties.HasKey(kTransferKey));
            uint64_t generation;
            {
                const std::lock_guard lock(m_mutex);
                RETURN_HR_IF(RO_E_CLOSED, !m_unadvise || !m_sink);
                m_sink = nullptr;
                generation = ++m_generation;
            }
            properties.Insert(kTransferKey, get_strong().as<winrt::Windows::Foundation::IInspectable>());
            auto timer = ThreadPoolTimer::CreateTimer(
                [weak = get_weak(), generation](const auto&) noexcept {
                    if (auto self = weak.get())
                    {
                        (void)self->Revoke(generation);
                    }
                },
                m_expiry);
            {
                const std::lock_guard lock(m_mutex);
                if (generation == m_generation)
                {
                    m_timer = std::move(timer);
                }
            }
            if (timer)
            {
                timer.Cancel();
            }
            return S_OK;
        });
        if (FAILED(hr))
        {
            (void)Stop();
        }
        return hr;
    }

    HRESULT STDMETHODCALLTYPE Resume(IVisualTreeServiceCallback* sink) noexcept override
    {
        return safety::GuardedCall("xaml.relay.resume", [&]() -> HRESULT {
            RETURN_HR_IF(E_POINTER, !sink);
            std::vector<std::pair<DWORD, DispatcherQueue>> targets;
            uint64_t generation;
            {
                const std::lock_guard lock(m_mutex);
                RETURN_HR_IF(RO_E_CLOSED, !m_unadvise || m_sink);
                generation = ++m_generation;
                for (auto& [id, entry] : m_queues)
                {
                    if (entry.dispatcher)
                    {
                        targets.emplace_back(id, entry.dispatcher);
                        entry.pending = true;
                    }
                }
                m_sink.copy_from(sink);
            }
            RemoveTransfer();
            // 新引擎在每个原 UI 队列重新解析句柄。增量在该队列取快照前只更新镜像。
            bool queued = false;
            for (auto& [id, queue] : targets)
            {
                // 辅助窗口可能已关闭，单个已销毁的队列不应妨碍任务栏队列。
                (void)safety::GuardedCall("xaml.relay.enqueue", [&] {
                    queued |= queue.TryEnqueue([weak = get_weak(), id, generation]() noexcept {
                        if (auto self = weak.get())
                        {
                            (void)safety::GuardedCall("xaml.relay.replay", [&] { self->Replay(id, generation); });
                        }
                    });
                });
            }
            return queued || targets.empty() ? S_OK : RO_E_CLOSED;
        });
    }

    HRESULT STDMETHODCALLTYPE Stop() noexcept override
    {
        return Revoke(0);
    }
    void Close() noexcept
    {
        (void)Stop();
    }

  private:
    void Replay(DWORD id, uint64_t generation)
    {
        std::vector<std::pair<ElementNode, WeakTarget>> snapshot;
        winrt::com_ptr<IVisualTreeServiceCallback> sink;
        {
            const std::lock_guard lock(m_mutex);
            if (id != ::GetCurrentThreadId() || generation != m_generation || !m_sink)
            {
                return;
            }
            sink = m_sink;
            auto handles = m_tree.Roots();
            for (size_t i = 0; i < handles.size(); ++i)
            {
                if (auto node = m_tree.Find(handles[i]); node && node->threadId == id)
                {
                    handles.insert(handles.end(), node->children.begin(), node->children.end());
                    snapshot.emplace_back(std::move(*node), m_targets.at(handles[i]));
                }
            }
            m_queues.at(id).pending = false;
        }
        for (const auto& [node, weak] : snapshot)
        {
            winrt::com_ptr<::IInspectable> target;
            if (weak)
            {
                (void)weak->Resolve(__uuidof(::IInspectable), target.put());
            }
            wil::unique_bstr type(::SysAllocString(node.type.c_str()));
            wil::unique_bstr name(::SysAllocString(node.name.c_str()));
            VisualElement element{};
            element.Handle = node.handle;
            element.Type = type.get();
            element.Name = name.get();
            // 同级按镜像顺序回放，追加到已有节点之后。
            (void)Deliver(sink.get(), {node.parent, node.handle, UINT_MAX}, element, VisualMutationType::Add,
                          target.get());
        }
    }

    void RemoveTransfer() noexcept
    {
        (void)safety::GuardedCall("xaml.relay.remove", [&] {
            ThreadPoolTimer timer{nullptr};
            {
                const std::lock_guard lock(m_mutex);
                timer = std::exchange(m_timer, nullptr);
            }
            if (timer)
            {
                timer.Cancel();
            }
            const auto properties = CoreApplication::Properties();
            const auto current = properties.TryLookup(kTransferKey).try_as<ITreeRelay>();
            if (current.get() == static_cast<ITreeRelay*>(this))
            {
                properties.Remove(kTransferKey);
            }
        });
    }

    HRESULT Revoke(uint64_t generation) noexcept
    {
        Subscription unadvise;
        {
            const std::lock_guard lock(m_mutex);
            if (!m_unadvise || (generation && generation != m_generation))
            {
                return S_FALSE;
            }
            ++m_generation;
            unadvise = std::exchange(m_unadvise, {});
            m_sink = nullptr;
            m_tree.Clear();
            m_targets.clear();
            m_queues.clear();
        }
        RemoveTransfer();
        return unadvise(static_cast<IVisualTreeServiceCallback2*>(this));
    }

    std::mutex m_mutex;
    uint64_t m_generation = 0;
    Subscription m_unadvise;
    std::chrono::milliseconds m_expiry;
    winrt::com_ptr<IVisualTreeServiceCallback> m_sink;
    ThreadPoolTimer m_timer{nullptr};
    const ResolveTarget m_resolve;
    ElementMirror m_tree;
    std::unordered_map<ElementHandle, WeakTarget> m_targets;
    std::unordered_map<DWORD, Queue> m_queues;
};
} // namespace

HRESULT SubscribeTree(IVisualTreeServiceCallback* callback, winrt::com_ptr<ITreeRelay>& relay,
                      const Subscription& advise, Subscription unadvise, ResolveTarget resolve,
                      std::chrono::milliseconds expiry, bool reuseOnly)
{
    winrt::com_ptr<ITreeRelay> pending;
    (void)safety::GuardedCall("xaml.relay.lookup", [&] {
        pending = CoreApplication::Properties().TryLookup(kTransferKey).try_as<ITreeRelay>();
    });
    if (pending)
    {
        const auto hr = pending->Resume(callback);
        if (FAILED(hr))
        {
            (void)pending->Stop();
            return hr;
        }
        relay = std::move(pending);
        return S_FALSE;
    }
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED), reuseOnly);
    auto observer = winrt::make_self<TreeRelay>(std::move(unadvise), callback, std::move(resolve), expiry);
    RETURN_IF_FAILED(advise(static_cast<IVisualTreeServiceCallback2*>(observer.get())));
    relay = observer.as<ITreeRelay>();
    return S_OK;
}
} // namespace gp::engine::xaml::detail
