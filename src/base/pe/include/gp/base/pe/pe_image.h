#pragma once

// 只读 PE 映像解析器：支持从已加载模块（HMODULE）、磁盘文件（SEC_IMAGE 映射）或内存字节缓冲区安全解析。
// 所有头字段、节表、导出表、导入表与 RSDS 调试目录访问均经过严格无溢出边界检查，畸形数据返回错误绝不崩溃。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <wil/resource.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#ifndef IMAGE_FILE_MACHINE_ARM64EC
#define IMAGE_FILE_MACHINE_ARM64EC 0xA641
#endif

namespace gp::base::pe
{

/// PE 节描述符（RVA 范围与节属性标志）。
struct PeSection
{
    std::string name;
    uint32_t virtualAddress = 0U;
    uint32_t virtualSize = 0U;
    uint32_t rawDataOffset = 0U;
    uint32_t rawDataSize = 0U;
    uint32_t characteristics = 0U;

    /// 判断当前节是否具备可执行属性（IMAGE_SCN_MEM_EXECUTE）；永不失败。
    [[nodiscard]] bool IsExecutable() const noexcept
    {
        return (characteristics & IMAGE_SCN_MEM_EXECUTE) != 0U;
    }
};

/// 已映射映像中的连续可读字节区间（用于可执行节特征码扫描与地址归属判定）。
struct PeExecutableRange
{
    uint32_t rva = 0U;
    uint32_t size = 0U;
    std::span<const std::byte> bytes;
};

/// CodeView PDB 7.0（RSDS）调试身份信息；字段顺序固定以支持结构化绑定。
struct CodeViewInfo
{
    std::string pdbName;
    GUID guid;
    uint32_t age;
};

/// PE 导入表中的单个符号标识：按名称导入时 name 非空（isByOrdinal 为 false）；按序号导入时 isByOrdinal 为 true。
struct ImportedSymbol
{
    std::string_view name;
    uint16_t ordinal = 0U;
    bool isByOrdinal = false;
};

/// 底层导入表遍历回调签名：返回 true 继续遍历，返回 false 提前停止。
using ImportVisitor = bool (*)(void* ctx, std::string_view dllName, const ImportedSymbol& sym, uintptr_t iatSlotAddr);

/// 已按 RVA 展开的 PE 映像只读视图封装（兼容 PE32+ 64 位与 PE32 32 位，识别 AMD64 / ARM64 / ARM64EC）。
class PeImage : private gp::base::core::NonCopyable
{
  public:
    /// 构造空（无效）映像对象；永不失败。
    PeImage() noexcept = default;

    PeImage(PeImage&&) noexcept = default;
    PeImage& operator=(PeImage&&) noexcept = default;
    ~PeImage() noexcept = default;

    /// 从当前进程已加载的模块句柄构造只读 PE 视图（不接管 HMODULE 生命周期，要求模块在 PeImage 存活期间未卸载）。
    /// 失败行为：句柄为空或未对齐返回 E_INVALIDARG；DOS/NT/节表畸形返回 HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT)；
    /// 内存不足返回 E_OUTOFMEMORY；永不抛异常。
    [[nodiscard]] static gp::Result<PeImage> FromModule(HMODULE module) noexcept;

    /// 从磁盘路径以只读 SEC_IMAGE 方式映射 PE 文件（系统加载器自动按 RVA 展开各节，不执行任何代码）。
    /// 失败行为：路径为空返回 E_INVALIDARG；文件不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；
    /// 非法或截断 PE 文件返回 HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT)；永不抛异常。
    [[nodiscard]] static gp::Result<PeImage> FromFile(std::wstring_view path) noexcept;

    /// 从内存中的 RVA 展开字节缓冲区构造只读 PE 视图（主要用于畸形 PE 边界防护测试，不复制底层字节）。
    /// 失败行为：缓冲区过小、DOS/NT 头损坏、e_lfanew 越界或任意节超出缓冲区时返回
    /// HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT)；永不抛异常。
    [[nodiscard]] static gp::Result<PeImage> FromMemory(std::span<const std::byte> mappedBytes) noexcept;

    /// 查询当前实例是否持有已通过校验的有效 PE 映像；永不失败。
    [[nodiscard]] bool IsValid() const noexcept
    {
        return m_base != nullptr && m_sizeOfImage > 0U;
    }

    /// 返回映像在当前进程虚拟地址空间中的映射基址（无效时为 0）；永不失败。
    [[nodiscard]] uintptr_t BaseAddress() const noexcept
    {
        return reinterpret_cast<uintptr_t>(m_base);
    }

    /// 返回目标架构机器码（支持识别 IMAGE_FILE_MACHINE_AMD64 / ARM64 / ARM64EC）；
    /// 当 AMD64 PE32+ 映像在 LoadConfig 中携带非零 CHPEMetadataPointer 时自动识别为 IMAGE_FILE_MACHINE_ARM64EC。
    [[nodiscard]] uint16_t Machine() const noexcept
    {
        return m_machine;
    }

    /// 返回 COFF 文件头原始 Machine 字段值；永不失败。
    [[nodiscard]] uint16_t RawMachine() const noexcept
    {
        return m_rawMachine;
    }

    /// 返回 COFF 文件头中的链接时间戳（TimeDateStamp）；永不失败。
    [[nodiscard]] uint32_t TimeDateStamp() const noexcept
    {
        return m_timeDateStamp;
    }

    /// 返回可选头中的映像总跨度字节数（SizeOfImage）；永不失败。
    [[nodiscard]] uint32_t SizeOfImage() const noexcept
    {
        return m_sizeOfImage;
    }

    /// 返回已解析并通过边界校验的全部节列表；永不失败。
    [[nodiscard]] std::span<const PeSection> Sections() const noexcept
    {
        return m_sections;
    }

    /// 按节名精确查找节信息（如 ".text"、".rdata"）。
    /// 失败行为：未找到对应名称的节或映像无效时返回 std::nullopt；永不抛异常。
    [[nodiscard]] std::optional<PeSection> FindSection(std::string_view name) const noexcept;

    /// 返回所有具备 IMAGE_SCN_MEM_EXECUTE 属性且位于已提交可读内存内的节字节范围；永不抛异常。
    [[nodiscard]] std::vector<PeExecutableRange> ExecutableRanges() const noexcept;

    /// 判断给定 RVA 是否落在任意可执行节的有效可读范围内；永不失败。
    [[nodiscard]] bool IsExecutableRva(uint32_t rva) const noexcept;

    /// 按导出函数名查找模块内函数 RVA（对转发导出字符串如 "NTDLL.RtlAllocateHeap" 返回 std::nullopt）。
    /// 失败行为：映像无导出表、未命中、目标为转发导出或导出目录畸形越界时返回 std::nullopt；永不抛异常。
    [[nodiscard]] std::optional<uint32_t> FindExport(std::string_view name) const noexcept;

    /// 按导出序号（Ordinal，含 Base 偏移后的真实序号）查找模块内函数 RVA。
    /// 失败行为：未命中、目标为转发导出或导出目录畸形越界时返回 std::nullopt；永不抛异常。
    [[nodiscard]] std::optional<uint32_t> FindExportByOrdinal(uint16_t ordinal) const noexcept;

    /// 遍历导入表中的所有导入项，向 callback 依次传入 (dllName, ImportedSymbol, iatSlotAddress)。
    /// callback 可返回 void（遍历全部）或 bool（返回 false 时提前终止遍历并返回 S_OK）。
    /// 失败行为：映像无效返回 E_HANDLE；导入描述符或 Thunk 越界损坏返回 HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT)；
    /// callback 若抛异常将被捕获并返回 E_FAIL，绝不向外传播异常。
    template <class Callback> HRESULT ForEachImport(Callback&& callback) const noexcept
    {
        static_assert(std::is_invocable_v<Callback&, std::string_view, const ImportedSymbol&, uintptr_t>,
                      "ForEachImport 回调签名必须接受 (dllName, ImportedSymbol, iatSlotAddress)。");

        auto trampoline = [](void* ctx, std::string_view dll, const ImportedSymbol& sym, uintptr_t slot) -> bool {
            auto& fn = *static_cast<std::remove_reference_t<Callback>*>(ctx);
            using ReturnType = std::invoke_result_t<Callback&, std::string_view, const ImportedSymbol&, uintptr_t>;
            try
            {
                if constexpr (std::is_same_v<ReturnType, bool>)
                {
                    return fn(dll, sym, slot);
                }
                else
                {
                    fn(dll, sym, slot);
                    return true;
                }
            }
            catch (...)
            {
                return false;
            }
        };

        return ForEachImportRaw(trampoline, static_cast<void*>(std::addressof(callback)));
    }

    /// 解析调试目录中的 RSDS（CodeView PDB 7.0）记录；pdbName 自动规范为不含本地构建目录的纯文件名。
    /// 失败行为：无调试目录、无 RSDS 记录或记录越界畸形时返回 std::nullopt；永不抛异常。
    [[nodiscard]] std::optional<CodeViewInfo> CodeView() const noexcept;

    /// 安全读取指定 RVA 起始、长度为 size 的只读字节切片。
    /// 失败行为：超出映像边界或落在未提交/不可读页面时返回 std::nullopt；永不抛异常。
    [[nodiscard]] std::optional<std::span<const std::byte>> Slice(uint32_t rva, size_t size) const noexcept;

  private:
    struct ReadableInterval
    {
        uint64_t beginRva = 0ULL;
        uint64_t endRva = 0ULL;
    };

    struct DataDirEntry
    {
        uint32_t rva = 0U;
        uint32_t size = 0U;
    };

    [[nodiscard]] static gp::Result<PeImage> ParseMappedImage(const std::byte* base, uint64_t maxAvailableBytes,
                                                              bool queryVirtualMemory, wil::unique_handle fileHandle,
                                                              wil::unique_handle mappingHandle,
                                                              wil::unique_mapview_ptr<const void> mappedView) noexcept;

    [[nodiscard]] bool IsRangeReadable(uint64_t rva, uint64_t size) const noexcept;
    [[nodiscard]] std::optional<std::string_view> ReadAsciiZ(uint32_t rva, size_t maxChars = 4096U) const noexcept;
    [[nodiscard]] HRESULT ForEachImportRaw(ImportVisitor visitor, void* context) const noexcept;

    wil::unique_handle m_file;
    wil::unique_handle m_mapping;
    wil::unique_mapview_ptr<const void> m_ownedView;

    const std::byte* m_base = nullptr;
    uint64_t m_mappedLimit = 0ULL;
    bool m_is64Bit = true;
    uint16_t m_rawMachine = 0U;
    uint16_t m_machine = 0U;
    uint32_t m_timeDateStamp = 0U;
    uint32_t m_sizeOfImage = 0U;

    DataDirEntry m_exportDir = {};
    DataDirEntry m_importDir = {};
    DataDirEntry m_debugDir = {};
    DataDirEntry m_loadConfigDir = {};

    std::vector<ReadableInterval> m_readableIntervals;
    std::vector<PeSection> m_sections;
};

} // namespace gp::base::pe
