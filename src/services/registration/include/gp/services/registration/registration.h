#pragma once

// 早期加载器（GlassLoader.dll）的 COM CLSID 与 ShellServiceObjects 注册、反注册及状态查询服务。
// 供安装包、宿主（/register、/unregister）、设置中心与 regsvr32 共用。

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <string>
#include <string_view>

namespace gp::services::registration
{

/// 注册表根配置：生产默认指向 HKLM（空前缀），测试可指向 HKCU 下的隔离测试路径。
struct RegistryRoot
{
    HKEY rootKey = HKEY_LOCAL_MACHINE;
    std::wstring_view subKeyPrefix{};
};

/// 早期加载器注册状态快照。
struct RegistrationStatus
{
    bool comRegistered = false;
    bool ssoRegistered = false;
    std::wstring registeredDllPath;
    bool pathMatches = false;
    bool elevatedRequired = false;
};

/// 注册表写入使用的公共常量（供安装包、测试与上层服务复用）。
inline constexpr wchar_t kLoaderDescription[] = L"GlassPill Loader";
inline constexpr wchar_t kClsidRootRelativePath[] = L"SOFTWARE\\Classes\\CLSID";
inline constexpr wchar_t kSsoRootRelativePath[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ShellServiceObjects";
inline constexpr wchar_t kInprocServer32SubKey[] = L"InprocServer32";
inline constexpr wchar_t kThreadingModelValueName[] = L"ThreadingModel";
inline constexpr wchar_t kThreadingModelValue[] = L"Apartment";
inline constexpr wchar_t kAutoStartValueName[] = L"AutoStart";

/// 查询早期加载器在指定注册表根下（默认 HKLM，64 位原生视图）的 COM 与 ShellServiceObjects 注册状态。
/// expectedDllPath 为期望的 GlassLoader.dll 路径，用于计算 pathMatches（不区分大小写并规范化路径分隔符）。
/// 失败行为：root.rootKey 为空返回 E_INVALIDARG；除键不存在外的系统错误或内存不足返回对应 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<RegistrationStatus> QueryRegistration(std::wstring_view expectedDllPath,
                                                               const RegistryRoot& root = {}) noexcept;

/// 按应用目录解析当前版本的加载器，供设置中心和诊断报告核对同一注册路径。
[[nodiscard]] gp::Result<RegistrationStatus> QueryLoaderRegistration(std::wstring_view directory,
                                                                     const RegistryRoot& root = {}) noexcept;

/// 在指定注册表根下（默认 HKLM，64 位原生视图）注册早期加载器的 COM CLSID 与 ShellServiceObjects 项（幂等）。
/// 写入目标为系统级根键（如 HKLM）时要求当前进程已管理员提权，否则直接返回 E_ACCESSDENIED。
/// 失败行为：dllPath 为空或 root.rootKey 为空返回 E_INVALIDARG；权限不足返回 E_ACCESSDENIED；
/// 其余注册表或内存错误返回对应 HRESULT；永不抛异常。
[[nodiscard]] HRESULT RegisterLoader(std::wstring_view dllPath, const RegistryRoot& root = {}) noexcept;

/// 从指定注册表根下（默认 HKLM，64 位原生视图）反注册早期加载器的 COM CLSID 与 ShellServiceObjects 项。
/// 目标项不存在视为成功（幂等）；目标为系统级根键时要求当前进程已管理员提权，否则返回 E_ACCESSDENIED。
/// 失败行为：root.rootKey 为空返回 E_INVALIDARG；权限不足返回 E_ACCESSDENIED；
/// 其余注册表或内存错误返回对应 HRESULT；永不抛异常。
[[nodiscard]] HRESULT UnregisterLoader(const RegistryRoot& root = {}) noexcept;

} // namespace gp::services::registration
