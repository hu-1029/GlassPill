#pragma once

// explorer 进程内离线异步符号解析调度服务：等待模块加载、查询本地缓存、特征码兜底与宿主请求协作。
// 遵守依赖铁律 R8 / R9：explorer 内绝不联网、绝不加载 dbghelp，所有完成回调统一投递至引擎线程执行。

#include <gp/base/core/noncopyable.h>
#include <gp/contracts/ipc/symbol_protocol.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/symbols/requirement.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace gp::engine::symbols
{

/// SymbolResolver 运行配置项；默认配置面向生产环境，测试中可注入隔离的缓存目录、内核对象前缀与超时阈值。
struct SymbolResolverOptions
{
    /// 符号偏移缓存与请求队列文件所在目录；为空时默认使用 %LOCALAPPDATA%\GlassPill\cache。
    std::wstring cacheDirectory{};
    /// 跨进程内核对象名称隔离前缀（插在 "Local\\" 之后）；为空时使用 contracts::ids 标准名称。
    std::wstring objectNamePrefix{};
    /// 等待宿主完成符号解析并发出响应事件的最大超时毫秒数。
    uint32_t responseTimeoutMs = contracts::ipc::kSymbolResponseTimeoutMs;
};

/// 作为引擎服务注册到 ServiceRegistry 的异步符号解析器。
class SymbolResolver final : private base::core::NonMovable
{
  public:
    /// 绑定引擎专用 STA 线程构造解析器；engineThread 的生命周期须覆盖本服务实例。
    explicit SymbolResolver(runtime::EngineThread& engineThread, SymbolResolverOptions options = {});
    ~SymbolResolver() noexcept;

    /// 异步解析一组符号需求（返回前深拷贝全部输入字符串与特征码规则，绝不阻塞调用线程）。
    /// 完成回调 onDone 总是在引擎线程上受保护执行，结果切片与输入 requirements 下标一一对应：
    /// 所有非 optional 的符号均找到时视为解析成功；任一未找到项在结果中标记为 Source::NotFound（address 为空），
    /// 由功能模块据此决定整体或局部降级。
    void ResolveAsync(std::string_view requester, std::span<const SymbolRequirement> requirements,
                      std::function<void(std::span<const ResolvedSymbol>)> onDone) noexcept;

  private:
    struct Impl;
    std::shared_ptr<Impl> m_impl;
};

} // namespace gp::engine::symbols
