# L2 engine：explorer 内基础设施

**只在 explorer.exe 进程内运行。** 为功能模块提供能力，但自身不包含任何具体功能。

| 模块 | 负责 | 不负责 | 依赖 |
|---|---|---|---|
| `safety` | 崩溃计数、安全模式、异常隔离 `GuardedCall`、看门狗 | 业务恢复 | base |
| `hook` | Detours 封装、原子挂钩事务、`HookRegistry` 登记和逆序卸载、钩子引用计数 | 函数地址的来源 | safety, base |
| `symbols` | explorer 内符号定位调度：等待模块加载 → 查缓存 → 向宿主请求 → 特征码兜底 | 挂钩、联网、解析 PDB | base |
| `dwm` | ACCENT_POLICY 和 DWM 窗口属性的类型化封装 | 应用时机和效果选择 | base |
| `shell` | 定位任务栏、开始菜单、搜索窗口；状态事件源（最大化、开始菜单、显示器、DPI） | 状态变化后的处理 | base, contracts |
| `xaml` | 进程内 TAP、可视树跟踪、元素规则引擎、修改属性并记录原值、UI 线程调度、动画 | 修改哪些元素 | safety, base |
| `runtime` | `IFeature` 接口、功能注册表、生命周期、设置分发、全局开关 | 任何具体功能 | safety, base, contracts |

禁止依赖 `services`、`ui`、`features`、`apps`。第三方库归属：Detours 只能用在 `hook`，C++/WinRT XAML 只能用在 `xaml`。explorer 内禁止联网、禁止界面、禁止长时间阻塞（R9）。

完整规则见 [module-map.md](../../docs/architecture/module-map.md)。
