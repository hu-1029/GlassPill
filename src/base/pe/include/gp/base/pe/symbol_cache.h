#pragma once

// 本地符号偏移缓存文件（GPSYMCACHE 1）编解码器：带 CRC32 完整性校验、临时文件原子替换与可选跨进程命名互斥体。

#include <gp/base/core/win32.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace gp::base::pe
{

/// 符号缓存文件加载状态分类，供损坏诊断与测试断言使用。
enum class CacheLoadStatus
{
    Ok,
    FileNotFound,
    IoError,
    InvalidHeader,
    MalformedLine,
    MissingCrc,
    CrcMismatch,
};

/// 跨进程本地符号 RVA 偏移缓存表。
/// 磁盘格式（UTF-8 无 BOM）：
/// - 首行："GPSYMCACHE 1"
/// - 数据行："<cacheKey>\t<symbolName>\t<rva 十六进制>"
/// - 末行："#crc32 <8位十六进制CRC32>"（覆盖首行至末行之前的全部字节）
class SymbolCache
{
  public:
    SymbolCache() noexcept = default;

    /// 从磁盘加载符号缓存文件。
    /// 若文件不存在、I/O 失败、头部/行格式非法或末尾 CRC32 校验不符，均安全返回空缓存，记录日志原因，
    /// 并通过返回对象的 LastLoadStatus() / LastLoadError()（及可选输出参数）报告原因；永不抛异常。
    [[nodiscard]] static SymbolCache Load(std::wstring_view path, CacheLoadStatus* outStatus = nullptr,
                                          std::string* outReason = nullptr) noexcept;

    /// 将当前缓存原子保存到 path（先写入同目录临时文件并刷盘，再通过 MoveFileExW 原子替换目标文件）。
    /// 当 mutexName 非空时，在写入与替换全程获取指定名称的跨进程命名互斥体以保证多进程并发安全。
    /// 失败行为：path 为空返回 E_INVALIDARG；互斥体超时返回 HRESULT_FROM_WIN32(WAIT_TIMEOUT)；
    /// 磁盘写入或替换失败返回对应 HRESULT；永不抛异常。
    [[nodiscard]] HRESULT Save(std::wstring_view path, std::wstring_view mutexName = {}) const noexcept;

    /// 查询指定模块 cacheKey 与符号名称对应的 RVA 偏移。
    /// 失败行为：未命中时返回 std::nullopt；永不抛异常。
    [[nodiscard]] std::optional<uint32_t> Lookup(std::wstring_view cacheKey,
                                                 std::string_view symbolName) const noexcept;

    /// 插入或覆盖一条 (cacheKey, symbolName) -> rva 映射记录。
    /// 失败行为：cacheKey 或 symbolName 为空、或包含制表符/换行符等破坏行格式的字符时返回 E_INVALIDARG；
    /// 内存不足返回 E_OUTOFMEMORY；成功返回 S_OK；永不抛异常。
    HRESULT Insert(std::wstring_view cacheKey, std::string_view symbolName, uint32_t rva) noexcept;

    /// 删除指定模块 cacheKey 关联的全部符号缓存项，返回被移除的符号条数；永不抛异常。
    size_t RemoveModule(std::wstring_view cacheKey) noexcept;

    /// 返回当前缓存中的符号总条数；永不失败。
    [[nodiscard]] size_t Size() const noexcept;

    /// 按缓存键、符号名顺序只读遍历已校验的记录。回调抛异常时停止并返回 E_FAIL。
    template <class Visitor> [[nodiscard]] HRESULT ForEachEntry(Visitor&& visit) const noexcept
    {
        try
        {
            for (const auto& [key, symbols] : m_entries)
            {
                for (const auto& [name, rva] : symbols)
                {
                    visit(std::wstring_view(key), std::string_view(name), rva);
                }
            }
            return S_OK;
        }
        catch (...)
        {
            return E_FAIL;
        }
    }

    /// 判断当前缓存是否为空；永不失败。
    [[nodiscard]] bool Empty() const noexcept
    {
        return Size() == 0U;
    }

    /// 返回最近一次通过 Load() 构造本对象时的加载状态（默认构造实例为 CacheLoadStatus::Ok）；永不失败。
    [[nodiscard]] CacheLoadStatus LastLoadStatus() const noexcept
    {
        return m_loadStatus;
    }

    /// 返回最近一次通过 Load() 构造本对象失败或损坏时的可读英文诊断原因（成功或未不存在时为空）；永不失败。
    [[nodiscard]] std::string_view LastLoadError() const noexcept
    {
        return m_loadError;
    }

  private:
    using SymbolMap = std::map<std::string, uint32_t, std::less<>>;
    using ModuleMap = std::map<std::wstring, SymbolMap, std::less<>>;

    [[nodiscard]] static SymbolCache MakeDegradedResult(CacheLoadStatus status, std::string reason,
                                                        CacheLoadStatus* outStatus, std::string* outReason) noexcept;

    ModuleMap m_entries;
    CacheLoadStatus m_loadStatus = CacheLoadStatus::Ok;
    std::string m_loadError;
};

} // namespace gp::base::pe
