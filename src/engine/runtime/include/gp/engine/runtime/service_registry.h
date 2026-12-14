#pragma once

// 按类型注册与获取 explorer 进程内引擎服务（如 HookRegistry、XamlHost、ShellStateSource 等），
// 使 engine/runtime 无需直接依赖其他同级引擎能力模块，由 apps/loader 在启动时统一装配注入。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include <wil/result.h>

#include <cstddef>
#include <memory>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gp::engine::runtime
{

/// 引擎服务注册表：以 std::type_index 为键管理共享服务实例，并在 Clear 或析构时严格按注册逆序释放。
class ServiceRegistry final : private base::core::NonCopyable
{
  public:
    ServiceRegistry() = default;
    ~ServiceRegistry() noexcept;

    ServiceRegistry(ServiceRegistry&& other) noexcept;
    ServiceRegistry& operator=(ServiceRegistry&& other) noexcept;

    /// 注册指定类型 T 的服务实例；若同类型已注册则替换旧实例，并将析构顺位更新至末尾。
    /// 失败行为：service 为空指针时抛出 wil::ResultException(E_INVALIDARG)。
    template <class T> void Register(std::shared_ptr<T> service)
    {
        using CleanType = std::remove_cv_t<T>;
        static_assert(!std::is_void_v<CleanType>, "ServiceRegistry 不支持注册 void 类型。");
        static_assert(!std::is_reference_v<T>, "ServiceRegistry 服务类型 T 不能为引用类型。");

        THROW_HR_IF(E_INVALIDARG, service == nullptr);
        std::shared_ptr<CleanType> normalized = std::const_pointer_cast<CleanType>(std::move(service));
        RegisterRaw(std::type_index(typeid(CleanType)), std::shared_ptr<void>(std::move(normalized)));
    }

    /// 按类型 T 获取已注册的服务指针；未注册时返回 nullptr，永不抛异常。
    template <class T> [[nodiscard]] T* Get() const noexcept
    {
        using CleanType = std::remove_cv_t<T>;
        static_assert(!std::is_void_v<CleanType>, "ServiceRegistry 不支持查询 void 类型。");
        static_assert(!std::is_reference_v<T>, "ServiceRegistry 服务类型 T 不能为引用类型。");

        return static_cast<T*>(GetRaw(std::type_index(typeid(CleanType))));
    }

    /// 按类型 T 获取必需的服务引用；未注册时抛出 wil::ResultException(E_NOINTERFACE)，由外层 GuardedCall 兜底。
    template <class T> [[nodiscard]] T& Require() const
    {
        T* instance = Get<T>();
        if (instance == nullptr)
        {
            THROW_HR(E_NOINTERFACE);
        }
        return *instance;
    }

    /// 查询指定类型 T 的服务是否已注册；永不失败。
    template <class T> [[nodiscard]] bool Contains() const noexcept
    {
        return Get<T>() != nullptr;
    }

    /// 返回当前已注册的服务总数；永不失败。
    [[nodiscard]] size_t Size() const noexcept
    {
        return m_entries.size();
    }

    /// 按注册逆序逐个释放并清空全部服务实例；幂等、永不抛异常。
    void Clear() noexcept;

  private:
    struct ServiceEntry
    {
        std::type_index type;
        std::shared_ptr<void> instance;
    };

    void RegisterRaw(std::type_index type, std::shared_ptr<void> instance);
    [[nodiscard]] void* GetRaw(std::type_index type) const noexcept;

    std::vector<ServiceEntry> m_entries;
    std::unordered_map<std::type_index, void*> m_lookup;
};

} // namespace gp::engine::runtime
