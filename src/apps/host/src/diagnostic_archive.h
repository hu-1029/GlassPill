#pragma once

#include <gp/base/core/win32.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace gp::apps::host
{
struct PrivacyNames
{
    std::wstring user;
    std::wstring computer;
    std::wstring profile;
    std::wstring dnsHost;
    [[nodiscard]] std::string Redact(std::string_view utf8) const;
};

// 仅支持 UTF-8 文件名、单卷 ZIP32 和 Store，无临时明文文件。
class DiagnosticArchive
{
  public:
    void Add(std::string_view name, std::string_view contents);
    [[nodiscard]] std::string Finish() &&;

  private:
    std::string m_data;
    std::string m_directory;
    uint32_t m_count = 0;
};
} // namespace gp::apps::host
