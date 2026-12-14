#pragma once

// 宿主侧本地 PDB 离线符号解析器：基于系统自带 dbghelp.dll、独立伪进程句柄与假基址映射计算函数 RVA。
// 遵守依赖铁律 R8 / R9：公开头文件绝不暴露任何 dbghelp.h 类型，所有 dbghelp 调用在内部通过全局互斥体串行化。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>
#include <gp/base/pe/module_identity.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace gp::services::symbol_resolver
{

/// SymLoadModuleExW 加载独立本地 PDB 文件时统一使用的固定伪基址。
inline constexpr uint64_t kPdbFakeBaseAddress = 0x10000000ULL;

/// 名称均为 UTF-8。没有独立修饰名的符号在两列中保留同一名称。
struct PdbSymbol
{
    std::string decorated;
    std::string undecorated;
    uint32_t rva = 0U;
};

/// 本地 PDB 符号 RVA 解析器（内部持有一组串行化的 dbghelp 伪进程会话，析构时自动卸载清理）。
class PdbParser final : private base::core::NonCopyable
{
  public:
    PdbParser() noexcept;
    PdbParser(PdbParser&&) noexcept;
    PdbParser& operator=(PdbParser&&) noexcept;
    ~PdbParser() noexcept;

    /// 打开指定路径的本地 PDB 文件并以 identity.sizeOfImage 挂载至固定假基址 0x10000000。
    /// 若当前实例已打开其他 PDB，会先自动关闭旧会话再加载新文件。
    /// 失败行为：pdbPath 为空或 sizeOfImage 为 0 返回 E_INVALIDARG；文件不存在返回
    /// HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；非 MSF 7.00 PDB 返回 HRESULT_FROM_WIN32(ERROR_INVALID_DATA)；
    /// dbghelp 加载失败返回对应 HRESULT；永不抛异常。
    [[nodiscard]] HRESULT Open(std::wstring_view pdbPath, const base::pe::ModuleIdentity& identity) noexcept;

    /// 关闭当前已打开的 PDB 会话并释放 dbghelp 句柄资源；幂等、永不失败。
    void Close() noexcept;

    /// 查询当前实例是否已成功打开有效 PDB；永不失败。
    [[nodiscard]] bool IsOpen() const noexcept;

    /// 在已打开的 PDB 中按符号名查找相对于模块基址的 RVA 偏移（符号地址减去固定假基址）。
    /// - decorated == false：启用 SYMOPT_UNDNAME 并调用 SymFromNameW 精确匹配未修饰名；
    /// - decorated == true：关闭 SYMOPT_UNDNAME 并通过 SymEnumSymbolsW 遍历公共符号表精确比较修饰名。
    /// 失败行为：未调用 Open 返回 E_HANDLE；symbol 为空返回 E_INVALIDARG；
    /// 未找到目标符号返回 HRESULT_FROM_WIN32(ERROR_NOT_FOUND)；永不抛异常。
    [[nodiscard]] gp::Result<uint32_t> FindRva(std::string_view symbol, bool decorated) const noexcept;

    /// 按区分大小写的 UTF-8 子串匹配任一名称，空串枚举全部具有有效 RVA 的符号。
    /// 未打开返回 E_HANDLE；过滤串非法返回 E_INVALIDARG；无匹配返回空向量。
    [[nodiscard]] gp::Result<std::vector<PdbSymbol>> EnumerateSymbols(std::string_view filter = {}) const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace gp::services::symbol_resolver
