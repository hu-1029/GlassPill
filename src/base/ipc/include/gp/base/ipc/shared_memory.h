#pragma once

// 跨进程命名共享内存封装：包含固定 16 字节头部校验（magic / version / size）与类型安全的 SharedSection<T>。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <wil/resource.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <type_traits>
#include <utility>

namespace gp::base::ipc
{

/// 共享内存标准头部（固定 16 字节），用于打开已有映射时校验魔数、协议版本号与结构大小。
struct SharedHeader
{
    uint32_t magic;
    uint32_t version;
    uint32_t size;
    uint32_t reserved;
};

static_assert(sizeof(SharedHeader) == 16U, "SharedHeader 大小必须固定为 16 字节。");
static_assert(std::is_trivially_copyable_v<SharedHeader>, "SharedHeader 必须为 trivially copyable 类型。");

namespace detail
{

/// 底层非模板共享内存句柄与映射视图包。
struct RawSharedSection
{
    wil::unique_handle mapping;
    wil::unique_mapview_ptr<void> view;
    bool createdNew = false;
};

/// 检测标准布局类型 T 是否已在偏移 0 处内嵌 SharedHeader header 成员（例如契约层的 SharedStateV1）。
template <class T, class = void> struct HasStandardLayoutHeaderMember : std::false_type
{
};

template <class T>
struct HasStandardLayoutHeaderMember<T, std::void_t<decltype(std::declval<T&>().header)>>
    : std::bool_constant<std::is_standard_layout_v<T> &&
                         std::is_same_v<decltype(std::declval<T&>().header), SharedHeader>>
{
};

template <class T, bool = HasStandardLayoutHeaderMember<T>::value>
struct HasEmbeddedHeaderAtOffsetZero : std::false_type
{
};

template <class T>
struct HasEmbeddedHeaderAtOffsetZero<T, true> : std::bool_constant<offsetof(T, header) == 0U>
{
};

/// 创建或打开底层命名文件映射并完成头部初始化（新建）或头部三元组校验（已存在）。
/// 失败行为：参数非法返回 E_INVALIDARG；头部不匹配返回 HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)；
/// 其余系统错误返回对应 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<RawSharedSection> CreateOrOpenRawSection(std::wstring_view name, size_t totalMappingBytes,
                                                                  uint32_t magic, uint32_t version,
                                                                  uint32_t expectedSize) noexcept;

/// 打开已存在的命名文件映射并校验头部 magic / version / size。
/// 失败行为：对象不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；头部不匹配返回
/// HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)；其余错误返回对应 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<RawSharedSection> OpenExistingRawSection(std::wstring_view name, size_t totalMappingBytes,
                                                                  uint32_t magic, uint32_t version,
                                                                  uint32_t expectedSize) noexcept;

} // namespace detail

/// 类型安全的跨进程共享内存节 RAII 封装。
/// 若 T 首字段即为 SharedHeader header（偏移 0），则直接按 sizeof(T) 映射并填充 T::header；
/// 若 T 未内嵌 SharedHeader，则在映射区首部自动前置对齐的 SharedHeader，Get() 返回紧随其后的 T*。
template <class T> class SharedSection : private gp::base::core::NonCopyable
{
    static_assert(!std::is_const_v<T>, "SharedSection<T> 的值类型 T 不能带有 const 限定。");
    static_assert(std::is_trivially_copyable_v<T>, "SharedSection<T> 要求 T 必须为 trivially copyable 类型。");
    static_assert(alignof(T) <= 65536U, "SharedSection<T> 对齐要求不得超过系统分配粒度 64KB。");
    static_assert(sizeof(T) <= static_cast<size_t>((std::numeric_limits<uint32_t>::max)()),
                  "SharedSection<T> 的 T 大小超出 uint32_t 上限。");

  public:
    /// 构造空（未映射）的共享内存对象；永不失败。
    SharedSection() noexcept = default;

    SharedSection(SharedSection&& other) noexcept
        : m_mapping(std::move(other.m_mapping)), m_view(std::move(other.m_view)),
          m_createdNew(std::exchange(other.m_createdNew, false))
    {
    }

    SharedSection& operator=(SharedSection&& other) noexcept
    {
        if (this != &other)
        {
            Close();
            m_mapping = std::move(other.m_mapping);
            m_view = std::move(other.m_view);
            m_createdNew = std::exchange(other.m_createdNew, false);
        }
        return *this;
    }

    ~SharedSection() noexcept = default;

    /// 创建或打开指定名称的共享内存（使用仅当前用户与 SYSTEM 可访问的 SDDL 描述符）。
    /// 新建时操作系统保证内存页清零并写入 SharedHeader；若对象已存在则自动校验 magic / version / size。
    /// 失败行为：名称为空返回 E_INVALIDARG；已有对象头部不匹配返回 HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)；
    /// 其余 Win32 错误返回对应 HRESULT；永不抛异常。
    [[nodiscard]] static gp::Result<SharedSection> CreateOrOpen(std::wstring_view name, uint32_t magic,
                                                                uint32_t version) noexcept
    {
        auto rawRes =
            detail::CreateOrOpenRawSection(name, kTotalMappingBytes, magic, version, static_cast<uint32_t>(sizeof(T)));
        GP_RETURN_IF_FAILED_RESULT(rawRes);
        return gp::Ok(SharedSection(std::move(rawRes).Value()));
    }

    /// 打开已存在的命名共享内存，并严格校验 SharedHeader 的 magic / version / size。
    /// 失败行为：名称为空返回 E_INVALIDARG；对象不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；
    /// magic / version / size 任一不匹配返回 HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)；永不抛异常。
    [[nodiscard]] static gp::Result<SharedSection> OpenExisting(std::wstring_view name, uint32_t magic,
                                                                uint32_t version) noexcept
    {
        auto rawRes =
            detail::OpenExistingRawSection(name, kTotalMappingBytes, magic, version, static_cast<uint32_t>(sizeof(T)));
        GP_RETURN_IF_FAILED_RESULT(rawRes);
        return gp::Ok(SharedSection(std::move(rawRes).Value()));
    }

    /// 返回共享数据区 T 的可变指针；未映射状态下返回 nullptr；永不失败。
    [[nodiscard]] T* Get() noexcept
    {
        if (!m_view)
        {
            return nullptr;
        }
        auto* baseBytes = static_cast<std::byte*>(m_view.get());
        return reinterpret_cast<T*>(baseBytes + kPayloadOffset);
    }

    /// 返回共享数据区 T 的只读指针；未映射状态下返回 nullptr；永不失败。
    [[nodiscard]] const T* Get() const noexcept
    {
        if (!m_view)
        {
            return nullptr;
        }
        const auto* baseBytes = static_cast<const std::byte*>(m_view.get());
        return reinterpret_cast<const T*>(baseBytes + kPayloadOffset);
    }

    /// 返回映射区起始处的只读 SharedHeader 指针；未映射状态下返回 nullptr；永不失败。
    [[nodiscard]] const SharedHeader* Header() const noexcept
    {
        return static_cast<const SharedHeader*>(m_view.get());
    }

    /// 查询本次实例是否为新建共享内存（CreateOrOpen 首次创建时为 true，打开已有对象或默认构造为 false）。
    [[nodiscard]] bool CreatedNew() const noexcept
    {
        return m_createdNew;
    }

    /// 查询当前共享内存映射是否有效；永不失败。
    [[nodiscard]] bool IsValid() const noexcept
    {
        return m_view != nullptr;
    }

    /// 解除视图映射并关闭文件映射句柄；幂等、永不失败。
    void Close() noexcept
    {
        m_view.reset();
        m_mapping.reset();
        m_createdNew = false;
    }

  private:
    static constexpr bool kHasEmbeddedHeader = detail::HasEmbeddedHeaderAtOffsetZero<T>::value;
    static constexpr size_t kPayloadOffset =
        kHasEmbeddedHeader ? 0U : ((sizeof(SharedHeader) + alignof(T) - 1U) & ~(alignof(T) - 1U));
    static constexpr size_t kTotalMappingBytes = kPayloadOffset + sizeof(T);

    explicit SharedSection(detail::RawSharedSection&& raw) noexcept
        : m_mapping(std::move(raw.mapping)), m_view(std::move(raw.view)), m_createdNew(raw.createdNew)
    {
    }

    wil::unique_handle m_mapping;
    wil::unique_mapview_ptr<void> m_view;
    bool m_createdNew = false;
};

} // namespace gp::base::ipc
