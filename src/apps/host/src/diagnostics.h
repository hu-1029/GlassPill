#pragma once

#include <gp/base/core/win32.h>

#include <future>
#include <string>

namespace gp::apps::host
{
class DiagnosticsExport
{
  public:
    // 常驻宿主只在主线程下发命令，等待和写盘在后台；独立命令行无需消息循环。
    void Start(HWND owner) noexcept;
    void Complete(HWND owner) noexcept;
    [[nodiscard]] int RunOnce() noexcept;

  private:
    struct Result
    {
        std::wstring path;
        HRESULT error = E_FAIL;
    };
    std::future<Result> m_job;
};
} // namespace gp::apps::host
