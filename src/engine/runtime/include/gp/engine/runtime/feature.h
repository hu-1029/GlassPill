#pragma once

// 功能模块统一插件契约 IFeature、静态元数据描述 FeatureInfo 与注册表项 FeatureRegistration。
// 新增任何功能只需独立实现 IFeature 并在 apps/loader 的功能清单中登记一行，无需改动 engine/runtime 代码。

#include <gp/base/config/config_store.h>
#include <gp/base/core/win32.h>
#include <gp/engine/runtime/feature_context.h>

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace gp::engine::runtime
{

/// 功能模块的静态元数据声明（所有视图成员须指向静态存储期或与功能实例等生命周期的常量数据）。
struct FeatureInfo
{
    /// 功能唯一 ASCII 标识符（如 "taskbar_transparency"，长度须小于 contracts::ipc::kFeatureIdCapacity）。
    std::string_view id;

    /// 供诊断与界面展示的可读名称。
    std::wstring_view displayName;

    /// 支持的最低 Windows 内部版本号（0 表示不限最低 Build）。
    uint32_t minBuild = 0U;

    /// 支持的最高 Windows 内部版本号（0 表示不限最高 Build）。
    uint32_t maxBuild = 0U;

    /// 与本功能互斥的其他功能 id 列表（冲突关系双向对称生效，同时启用时先注册者优先运行）。
    std::span<const std::string_view> conflictsWith{};
};

/// 所有 explorer 进程内功能模块必须实现的统一生命周期契约接口。
class IFeature
{
  public:
    /// 销毁功能模块实例。
    /// - 调用线程：引擎专用工作线程（EngineThread）或运行时关闭线程串行调用；运行时保证若功能曾进入运行态，
    ///   析构前必已先行调用过 Stop()。
    /// - 可否失败：不可失败（noexcept），严禁抛出任何异常。
    /// - 失败后的责任：本函数仅负责释放纯内存资源，一切对系统的修改必须在 Stop() 中完成撤销；
    ///   析构中若违约抛出异常将直接触发 std::terminate。
    virtual ~IFeature() = default;

    /// 返回当前功能的静态元数据描述（唯一 ID、显示名、Build 范围与冲突列表）。
    /// - 调用线程：主要由引擎工作线程（EngineThread）调用；因返回只读静态元数据，实现须保证任意线程只读安全。
    /// - 可否失败：不可失败（noexcept），不得抛出异常或返回悬垂引用。
    /// - 失败后的责任：本函数不允许失败，实现方必须返回生命周期覆盖整个功能实例的常量 FeatureInfo 引用。
    [[nodiscard]] virtual const FeatureInfo& Info() const noexcept = 0;

    /// 根据给定设置存储判断用户当前是否启用了本功能。
    /// - 调用线程：引擎专用工作线程（EngineThread）上串行调用。
    /// - 可否失败：正常路径经 ConfigStore::Get 读取（自动回退默认值）不应失败；若意外抛出异常或触发结构化异常，
    ///   外层由 GuardedCall 捕获隔离。
    /// - 失败后的责任：本函数为只读纯查询，不得产生任何系统状态副作用；若意外抛出异常导致调用失败，
    ///   FeatureManager 将按需调用 Stop() 清理并将该功能隔离标记为 Faulted。
    [[nodiscard]] virtual bool IsEnabledInSettings(const base::config::ConfigStore& config) const = 0;

    /// 启动功能并应用挂钩、DWM 或 XAML 修改。
    /// - 调用线程：引擎专用工作线程（EngineThread）上串行调用（需切往 XAML UI 线程的子任务由功能内部经引擎服务调度）。
    /// - 可否失败：允许失败（返回失败的 HRESULT，或抛出异常由外层 GuardedCall 捕获并转换为失败 HRESULT）。
    /// - 失败后的责任：返回失败 HRESULT 前，功能必须自行按逆序回滚并清理本次 Start 中已完成的部分初始化；
    ///   此外 FeatureManager 捕获到失败或异常后，会将该功能标记为 Faulted，并在 GuardedCall 保护下兜底调用一次
    ///   Stop()，保证系统不残留半成品状态且不影响其他功能继续启动和运行。
    [[nodiscard]] virtual HRESULT Start(FeatureContext& context) = 0;

    /// 停止功能并完整还原对 explorer 与系统所做的一切修改。
    /// - 调用线程：引擎专用工作线程（EngineThread）上串行调用（多模块统一停止时按注册逆序调用）。
    /// - 可否失败：不可失败（noexcept），外层同时由 GuardedCall 包裹以隔离意外的结构化异常。
    /// - 失败后的责任：必须完整、幂等地撤销全部系统修改（卸载挂钩组、还原 DWM 与 XAML 原始属性、注销事件订阅与定时器），
    ///   且必须能安全处理 Start() 中途失败后的兜底清理调用；若底层某个还原 API 返回错误，须在内部记录日志并继续完成其余
    ///   清理步骤，绝不允许向外抛异常或遗留指向本模块的悬挂回调。
    virtual void Stop() noexcept = 0;

    /// 在功能保持运行态（Running）期间响应设置项热更新。
    /// - 调用线程：引擎专用工作线程（EngineThread）上串行调用，仅当功能当前处于 Running 且最新设置仍为启用时调用。
    /// - 可否失败：允许局部失败（推荐在内部对失败子项平滑降级、记录日志并通过 FeatureContext::ReportStatus 上报诊断码；
    ///   若抛出未捕获异常或触发结构化异常，外层由 GuardedCall 拦截）。
    /// - 失败后的责任：局部参数应用失败时功能应保持既有稳定状态或自行回滚当次变更；若因未捕获异常/结构化异常导致调用失败，
    ///   FeatureManager 将把该功能标记为 Faulted，并在 GuardedCall 保护下立即调用 Stop() 撤销其全部系统修改。
    virtual void OnSettingsChanged(const base::config::ConfigStore& config) = 0;
};

/// 单个功能模块的静态注册表项（供 apps/loader 的功能清单集中声明并传入 FeatureManager::Register）。
struct FeatureRegistration
{
    /// 功能唯一 ASCII 标识符（应与创建出的 IFeature::Info().id 保持一致）。
    std::string_view id;

    /// 无状态工厂函数指针，创建该功能模块的独立实例。
    std::unique_ptr<IFeature> (*create)() = nullptr;
};

} // namespace gp::engine::runtime
