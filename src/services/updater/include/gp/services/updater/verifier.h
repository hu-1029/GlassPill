#pragma once

#include <gp/base/core/win32.h>

#include <string_view>

namespace gp::services::updater
{
/// 预期摘要必须是完整的 64 位十六进制文本，大小写均可。
[[nodiscard]] HRESULT VerifyFileSha256(std::wstring_view filePath, std::string_view expectedHex) noexcept;

/// 仅接受受信任签名，必须提供签名证书的完整使用者通用名称（CN）。
[[nodiscard]] HRESULT VerifyAuthenticodeSignature(std::wstring_view filePath,
                                                  std::wstring_view expectedSubjectName) noexcept;
} // namespace gp::services::updater
