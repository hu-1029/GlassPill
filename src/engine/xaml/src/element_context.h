#pragma once

#include <gp/base/core/win32.h>

#include "ui_dispatcher.h"

#include <winrt/Windows.UI.Xaml.h>

#include <memory>
#include <utility>

namespace gp::engine::xaml::detail
{
struct ElementContext
{
    DWORD threadId = 0;
    std::shared_ptr<UiDispatcher> dispatcher;
    winrt::weak_ref<winrt::Windows::UI::Xaml::FrameworkElement> target;

    HRESULT Enqueue(UiDispatcher::Task task) const noexcept
    {
        return dispatcher->RunOn(threadId, std::move(task));
    }
};
} // namespace gp::engine::xaml::detail
