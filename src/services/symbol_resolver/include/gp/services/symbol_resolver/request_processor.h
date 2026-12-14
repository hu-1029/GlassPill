#pragma once

// 宿主侧符号请求处理器：在线程池监听引擎符号请求事件，校验模块身份、下载并解析 PDB、原子更新偏移缓存并唤醒引擎。
// 遵守依赖铁律 R8 / R9：仅在用户进程侧运行，支持通过 stop_token 在下载中途即时取消退出。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>
#include <gp/contracts/ids/ids.h>
#include <gp/services/symbol_resolver/pdb_downloader.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace gp::services::symbol_resolver
{

/// 符号在 PDB 中不存在时写入 SymbolCache 的负缓存 RVA 哨兵值（与 engine/symbols 保持一致，避免反复请求）。
inline constexpr uint32_t kSymbolNotFoundRva = 0xFFFFFFFFU;

/// RequestProcessor 使用的文件与符号存储路径配置。
struct ProcessorPaths
{
    /// 引擎写入的待解析请求队列文件路径（通常为 %LOCALAPPDATA%\GlassPill\cache\symbol-requests-v1.txt）。
    std::wstring requestFilePath;
    /// 跨进程共享的本地符号偏移缓存文件路径（通常为 %LOCALAPPDATA%\GlassPill\cache\symbols-v1.cache）。
    std::wstring cacheFilePath;
    /// 本地下载存放原始 PDB 文件的符号根目录（通常为 %LOCALAPPDATA%\GlassPill\symbols）。
    std::wstring localSymbolStore;
    /// 远程符号服务器根 URL（默认微软官方符号服务器，测试时可替换为本地测试地址）。
    std::wstring symbolServer = kDefaultSymbolServer;
    /// 单个 PDB 文件下载超时时间（毫秒）。
    uint32_t downloadTimeoutMs = 60000U;
};

/// RequestProcessor 使用的跨进程同步内核对象名称集合；默认采用 contracts::ids 标准名称。
struct ProcessorEventNames
{
    std::wstring requestEventName = contracts::ids::kSymbolRequestEvent;
    std::wstring responseEventName = contracts::ids::kSymbolResponseEvent;
    std::wstring requestMutexName = contracts::ids::kSymbolRequestMutex;
    std::wstring cacheMutexName = contracts::ids::kSymbolCacheMutex;

    /// 生成在 "Local\" 之后注入指定隔离前缀的全套事件与互斥体名称（供单测与同进程端到端验证使用）；永不抛异常。
    [[nodiscard]] static ProcessorEventNames WithPrefix(std::wstring_view objectNamePrefix) noexcept;
};

/// 宿主后台符号请求处理服务。
class RequestProcessor final : private base::core::NonMovable
{
  public:
    RequestProcessor() noexcept;
    ~RequestProcessor() noexcept;

    /// 启动后台线程池监听 kSymbolRequestEvent；若启动瞬间请求文件中已存在未处理请求，会立即调度处理一次。
    /// 失败行为：已处于运行状态返回 HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED)；
    /// 关键路径或事件名为空返回 E_INVALIDARG；目录或内核对象创建失败返回对应 HRESULT；永不抛异常。
    [[nodiscard]] HRESULT Start(ProcessorPaths paths, ProcessorEventNames eventNames = {}) noexcept;

    /// 请求取消正在进行的 PDB 下载（触发内部 stop_token）并等待所有线程池回调安全排空退出；幂等、永不失败。
    void Stop() noexcept;

    /// 查询服务当前是否处于运行状态；永不失败。
    [[nodiscard]] bool IsRunning() const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace gp::services::symbol_resolver
