#pragma once

#include <gp/base/core/result.h>

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace gp::base::config
{
// 仅用于受信任的本地绝对路径。独占旁路锁的生命周期跨越读、校验和原子替换。
// 文件不存在返回 ERROR_FILE_NOT_FOUND。争用立即返回 ERROR_BUSY，不排队。
class PrivateFile
{
  public:
    [[nodiscard]] static gp::Result<std::unique_ptr<PrivateFile>> Open(const std::wstring& path) noexcept;
    [[nodiscard]] virtual gp::Result<std::vector<uint8_t>> Read() const noexcept = 0;
    [[nodiscard]] virtual HRESULT Replace(std::span<const uint8_t> bytes) noexcept = 0;
    virtual ~PrivateFile() = default;
};
} // namespace gp::base::config
