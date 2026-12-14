#pragma once

// 宿主侧微软符号服务器 PDB 下载器：纯函数 URL/路径构造、WinHTTP 自动代理与可取消下载、MSF 7.00 签名头校验。
// 遵守依赖铁律 R8 / R9：仅在用户进程侧使用，公开头文件绝不暴露任何 WinHTTP 类型。

#include <gp/base/core/result.h>
#include <gp/base/pe/module_identity.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>

namespace gp::services::symbol_resolver
{

/// 默认微软公开符号服务器根 URL。
inline constexpr wchar_t kDefaultSymbolServer[] = L"https://msdl.microsoft.com/download/symbols";

/// 符号服务器 HTTP 请求标准 User-Agent。
inline constexpr wchar_t kSymbolServerUserAgent[] = L"Microsoft-Symbol-Server/10.0.0.0";

/// PDB 7.0（MSF 7.00）文件头魔数前缀。
inline constexpr std::string_view kPdbMsf7SignaturePrefix = "Microsoft C/C++ MSF 7.00";

/// PDB 下载配置项。
struct DownloadOptions
{
    std::wstring symbolServer = kDefaultSymbolServer;
    std::wstring localStore;
    uint32_t timeoutMs = 60000U;
};

/// 构造符号服务器 PDB 下载 URL，格式："<symbolServer>/<pdbName>/<GUID><age>/<pdbName>"。
/// 失败行为：identity 不含有效 pdbName 或 symbolServer 为空/含非法控制字符时返回 E_INVALIDARG；
/// 内存不足返回 E_OUTOFMEMORY；永不抛异常。
[[nodiscard]] gp::Result<std::wstring> BuildPdbDownloadUrl(
    const base::pe::ModuleIdentity& identity, std::wstring_view symbolServer = kDefaultSymbolServer) noexcept;

/// 构造本地符号存储中的 PDB 完整路径，格式："<localStore>\<pdbName>\<GUID><age>\<pdbName>"。
/// 失败行为：identity 不含有效 pdbName 或 localStore 为空/含非法字符时返回 E_INVALIDARG；
/// 内存不足返回 E_OUTOFMEMORY；永不抛异常。
[[nodiscard]] gp::Result<std::wstring> BuildLocalPdbPath(const base::pe::ModuleIdentity& identity,
                                                         std::wstring_view localStore) noexcept;

/// 校验字节缓冲区开头是否包含合法的 PDB MSF 7.00 签名头（"Microsoft C/C++ MSF 7.00"）；永不失败。
[[nodiscard]] bool IsValidPdbHeader(std::span<const std::byte> headerBytes) noexcept;

/// 下载模块对应的 PDB 文件至本地符号目录并返回本地完整路径。
/// - 若目标路径 "<localStore>\<pdbName>\<GUID><age>\<pdbName>" 已存在且头部有效，直接返回无需联网；
/// - 经 WinHTTP 自动识别系统代理、跟随重定向，先下载至同目录 .partial 临时文件，校验 MSF 7.00 签名头后原子重命名；
/// - HTTP 404 返回 ERROR_FILE_NOT_FOUND；stopToken 取消返回 ERROR_CANCELLED（均为对应 HRESULT）。
/// 永不抛异常。
[[nodiscard]] gp::Result<std::wstring> DownloadPdb(const base::pe::ModuleIdentity& identity,
                                                   const DownloadOptions& options,
                                                   std::stop_token stopToken = {}) noexcept;

} // namespace gp::services::symbol_resolver
