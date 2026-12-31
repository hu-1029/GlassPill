#pragma once

#include <gp/base/core/win32.h>

// 经典 COM 定义必须先于 C++/WinRT。
#include <unknwn.h>

// C++/WinRT 适配 IUnknown。
#include <winrt/base.h>

#include <chrono>
#include <functional>
#include <xamlom.h>

namespace winrt
{
// 经典 COM 的派生接口共用一张虚表，但两个 IID 都必须可查询。
template <> inline bool is_guid_of<IVisualTreeServiceCallback2>(guid const& id) noexcept
{
    return is_guid_of<IVisualTreeServiceCallback2, IVisualTreeServiceCallback>(id);
}
} // namespace winrt

namespace gp::engine::xaml::detail
{
// 对象只在其原 UI 回调中借用，新会话不能假设旧诊断句柄仍可解析。
struct __declspec(uuid("A823E56A-2513-4B0B-A153-FE764CC5872B")) IElementSink : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE OnAdd(ParentChildRelation relation, VisualElement element,
                                            IInspectable* target) noexcept = 0;
};

// 同一桌面内跨版本使用的私有 COM 接口。变更 ABI 时同时替换 IID 和交接键。
struct __declspec(uuid("BF4E207D-D13A-4745-947C-CB4E82CB3BC1")) ITreeRelay : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Suspend() noexcept = 0;
    virtual HRESULT STDMETHODCALLTYPE Resume(IVisualTreeServiceCallback* sink) noexcept = 0;
    virtual HRESULT STDMETHODCALLTYPE Stop() noexcept = 0;
};

// S_OK 表示首次订阅，S_FALSE 表示复用已有订阅。
using ResolveTarget = std::function<HRESULT(InstanceHandle, IInspectable**)>;
using Subscription = std::function<HRESULT(IVisualTreeServiceCallback*)>;
HRESULT SubscribeTree(IVisualTreeServiceCallback* callback, winrt::com_ptr<ITreeRelay>& relay,
                      const Subscription& advise, Subscription unadvise, ResolveTarget resolve = {},
                      std::chrono::milliseconds expiry = std::chrono::seconds(30), bool reuseOnly = false);
} // namespace gp::engine::xaml::detail
