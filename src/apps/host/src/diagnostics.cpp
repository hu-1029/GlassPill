#include "diagnostics.h"

#include "diagnostic_report.h"
#include "host_text.h"
#include "message_window.h"

#include <filesystem>
#include <shellapi.h>

namespace gp::apps::host
{
namespace
{
using base::i18n::GetString;

void Notify(HWND owner, HRESULT hr, const std::wstring& path) noexcept
try
{
    const auto title = GetString("host.dialog.title");
    if (FAILED(hr))
    {
        ::MessageBoxW(owner, GetString("host.dialog.export_failed").c_str(), title.c_str(), MB_ICONERROR);
        return;
    }
    const auto message =
        FormatHostText(hr == S_FALSE ? "host.dialog.export_partial" : "host.dialog.export_done", L"{path}", path);
    if (::MessageBoxW(owner, message.c_str(), title.c_str(), MB_YESNO | MB_ICONINFORMATION) == IDYES)
    {
        const auto folder = std::filesystem::path(path).parent_path();
        ::ShellExecuteW(owner, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}
catch (...)
{
}
} // namespace

void DiagnosticsExport::Start(HWND owner) noexcept
try
{
    if (m_job.valid())
        return;
    DiagnosticRequest request;
    request.Begin();
    m_job = std::async(std::launch::async, [owner, request = std::move(request)]() mutable {
        Result result;
        result.error = ExportReport(request, result.path);
        ::PostMessageW(owner, MessageWindow::kDiagnosticsReady, 0, 0);
        return result;
    });
}
catch (...)
{
    Notify(owner, E_FAIL, {});
}

void DiagnosticsExport::Complete(HWND owner) noexcept
try
{
    if (!m_job.valid())
        return;
    auto result = m_job.get();
    Notify(owner, result.error, result.path);
}
catch (...)
{
    Notify(owner, E_FAIL, {});
}

int DiagnosticsExport::RunOnce() noexcept
{
    DiagnosticRequest request;
    request.Begin();
    std::wstring path;
    const auto hr = ExportReport(request, path);
    Notify(nullptr, hr, path);
    return FAILED(hr) ? 1 : 0;
}
} // namespace gp::apps::host
