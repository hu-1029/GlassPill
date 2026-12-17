#pragma once

// 诊断页：只读展示引擎共享状态、功能状态与错误码、冲突软件与系统版本，并通过后台线程订阅 kEngineStatusEvent 实时刷新。

#include <gp/base/core/win32.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/ui/framework/controls/info_bar.h>
#include <gp/ui/framework/controls/text_block.h>
#include <gp/ui/framework/element.h>

#include "app_context.h"
#include "page.h"
#include "shared_state_reader.h"

#include <wil/resource.h>

#include <string>
#include <string_view>
#include <thread>

namespace gp::apps::settings
{

/// 将 UTF-16 文本写入 Windows 剪贴板（CF_UNICODETEXT）；失败返回对应 HRESULT。
[[nodiscard]] HRESULT CopyTextToClipboard(HWND ownerHwnd, std::wstring_view text) noexcept;

/// 打开 GlassPill 本地日志目录（%LOCALAPPDATA%\GlassPill\logs），目录不存在时自动创建。
[[nodiscard]] HRESULT OpenLogsDirectory(HWND ownerHwnd) noexcept;

class DiagnosticsPage final : public IPage
{
  public:
    explicit DiagnosticsPage(AppContext& context) noexcept;
    ~DiagnosticsPage() override;

    [[nodiscard]] std::wstring Title() const override;
    [[nodiscard]] std::wstring Icon() const override;
    void BuildContent(ui::framework::Element& root) override;
    void OnShown() override;
    void OnHidden() override;

    /// 供单元测试或 UI 线程主动触发一次诊断数据刷新。
    void Refresh() noexcept;

    /// 获取最近一次格式化生成的诊断文本报告（供剪贴板复制与单元测试校验）。
    [[nodiscard]] const std::wstring& LastReport() const noexcept
    {
        return m_lastReport;
    }

  private:
    void StartStatusSubscription() noexcept;
    void StopStatusSubscription() noexcept;
    void HandleOpenLogs() noexcept;
    void HandleCopyDiagnostics() noexcept;

    static LRESULT CALLBACK NotifyWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) noexcept;

    AppContext& m_context;
    SharedStateReader m_reader;
    std::wstring m_lastReport;

    ui::framework::InfoBar* m_actionFeedback = nullptr;
    ui::framework::InfoBar* m_statusBanner = nullptr;
    ui::framework::TextBlock* m_engineStatusText = nullptr;
    ui::framework::TextBlock* m_loadPathText = nullptr;
    ui::framework::TextBlock* m_engineVersionText = nullptr;
    ui::framework::TextBlock* m_lastErrorText = nullptr;
    ui::framework::StackPanel* m_featuresList = nullptr;
    ui::framework::TextBlock* m_conflictsText = nullptr;
    ui::framework::TextBlock* m_systemVersionText = nullptr;

    HWND m_notifyHwnd = nullptr;
    wil::unique_event m_stopEvent;
    base::ipc::NamedEvent m_statusEvent;
    std::thread m_watcherThread;
};

} // namespace gp::apps::settings
