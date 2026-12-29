# 功能：透明任务栏（v0.1）

| 项 | 内容 |
|---|---|
| 功能 ID | `taskbar_transparency`（冲突功能：`taskbar_classic`） |
| 负责 | 为 Windows 11 原生任务栏设置系统默认、透明、纯色或亚克力材质，根据各显示器上的桌面、窗口最大化、开始菜单、搜索和任务视图状态平滑切换 |
| 不负责 | 任务栏布局重排、不合并按钮、四边停靠、自绘开始按钮或托盘图标（属于以后的 `taskbar_classic`） |
| 支持 Build | ≥ 22621（22H2 / 23H2 / 24H2 / 25H2，实机规则在 B11 逐一校准） |
| 用到的引擎能力 | `xaml`（背景/分割线规则与动画）、`dwm`（`ACCENT_POLICY` 与 `HostBackdrop`）、`hook`（IAT/Detours 拦截 explorer 重置效果）、`shell`（状态事件、显示器与任务栏定位）、`runtime`（生命周期、安全隔离与状态上报） |
| 设置契约 | `src/contracts/settings/include/gp/contracts/settings/taskbar_transparency.h` |
| 设置页 | `src/apps/settings/pages/taskbar_transparency/`（B10 实现） |
| B11 验收清单 | `docs/testing/taskbar_transparency.md` |

---

## 内部结构

| 文件 | 职责 |
|---|---|
| `CMakeLists.txt` | 构建静态库 `gp_feature_taskbar_transparency`（别名 `gp::feature_taskbar_transparency`），仅依赖 `engine/*`、`contracts`、`base` |
| `include/gp/features/taskbar_transparency/factory.h` | 唯一公开头文件，暴露 `CreateTaskbarTransparencyFeature()` 工厂函数 |
| `src/feature_layers.h` | 模块私有子组件生命周期抽象（`IDwmLayer`、`IXamlLayer`、`IShellLayer`）及单元测试替身工厂声明 |
| `src/feature.cpp` | `TaskbarTransparencyFeature : IFeature` 总装：按阶段顺序启动与失败逆序回滚、健康/降级状态聚合上报、热更新与 `Enabled` 开关免重启启停 |
| `src/settings_model.h` / `src/settings_model.cpp` | `TransparencySettings` 纯数据结构与 `LoadSettings()`（含非法值回退与 `Override` 继承解析） |
| `src/accent_controller.h` / `src/accent_controller.cpp` | DWM 层：枚举并监听本进程任务栏窗口创建/销毁，无锁原子快照防回滚；钩子失败时自动降级并继续直写 DWM 效果 |
| `rules/dwm_rules.h` | DWM 合成属性的 IAT 模块与导入名定义（两个导入均命中时用局部 IAT，否则回退函数入口挂钩） |
| `src/xaml_background.h` / `src/xaml_background.cpp` | 根据宿主窗口识别显示器，隐藏原生背景和可选分割线，启动 5 秒后检查规则命中情况 |
| `src/state_machine.h` / `src/state_machine.cpp` | 纯逻辑状态机：`ResolveState` 优先级决议（`StartOpen > SearchOpen > TaskViewOpen > Maximized > Desktop`）、`EffectFor` 继承、`TransparencyStateMachine` 多显示器增量计算（全屏冻结） |
| `src/transition_coordinator.h` / `src/transition_coordinator.cpp` | 按显示器编排 DWM 与 XAML的交接时序（防止中间帧露底），打断时凭弱引用令牌作废旧完成回调，重建/DPI/主题变化时即时刷新 |
| `rules/taskbar_rules.h` | 按 Windows Build 分组（22621/22631 与 26100+）的主选择器与备选选择器草案（全部带「待 B11 校准」标记） |

---

## 生命周期、部分回滚与热更新

1. **四阶段启动与严格逆序回滚**：
   - `Start(FeatureContext&)` 按固定顺序启动：① `TransparencyStateMachine` → ② DWM 层（`AccentController`）→ ③ XAML 层（`XamlBackground`）→ ④ Shell 状态监听与首帧同步（`ShellStateSource` + `TransitionCoordinator`）。
   - 状态机、DWM 和 XAML 共用一份启动配置。DWM 先监听窗口并枚举已有任务栏，直接应用效果。
   - 在 XAML 启动后安装 DWM 防回滚钩子，避免备用安装阻塞首次规则匹配。XAML 降级时仍尝试安装，停止时由 DWM 层统一撤销。
   - 任意阶段返回失败 `HRESULT` 或抛出异常时，RAII 回滚守卫立即按启动**严格逆序**调用所有已启动子组件的 `Stop()`，清空内部状态并返回失败 `HRESULT`，交由 `FeatureManager` 将本功能标记为 `Faulted`（记录原始 `HRESULT`），不残留半成品钩子或 XAML 规则。
2. **热更新与 `TransitionMs` 即时生效**：
   - `OnSettingsChanged(config)` 重新 `LoadSettings` 驱动状态机计算增量变化，并以最新 `TransitionMs` 触发带动画切换。
   - 修改过渡时长不会重播静止窗口的动画，后续状态切换及停止还原立即使用新时长。
3. **免重启停用与重启用**：
   - 当 `TaskbarTransparency.Enabled` 或 `General.Enabled` 切为 `false` 时，`FeatureManager` 调用 `Stop()`：按逆序退订 Shell 事件并作废待完成过渡 → 以当前 `TransitionMs` 带动画移除 XAML 规则集还原原生属性 → 卸载 DWM 钩子（仅在自身曾成功安装时）、恢复原始 DWM 属性并发送 `WM_DWMCOMPOSITIONCHANGED` → 重置状态机。
   - 再次开启开关时，在同一实例上直接 `Start()` 重新挂接各子组件并同步当前状态，无需重启 `explorer.exe`。

---

## 降级策略与共享状态上报

所有状态通过 `FeatureContext::ReportStatus` 汇总至 `FeatureManager`，最终同步写入跨进程共享内存 `SharedStateV1::engine.features` 槽位（`FeatureStatus` + 原因 `HRESULT`）：

| 运行场景 | 上报状态 | 上报 `HRESULT` | 实际行为与日志 |
|---|---|---|---|
| DWM 钩子与 XAML 层均正常启动 | `Running` | `S_OK` | 提供四种材质、动画过渡与防回滚保护 |
| `XamlHost` / `RuleEngine` 缺失或 XAML 挂入/注册规则失败 | `Degraded` | `E_NOINTERFACE` 或底层失败 `HRESULT` | 输出 `Warn` 日志；继续使用 DWM 层（效果受原生 XAML 背景遮挡而打折，但仍有作用），`TransitionCoordinator` 自动切为同步直出 DWM |
| 启动 5 秒后任意必需 XAML 规则主备均未命中 | `Degraded` | `HRESULT_FROM_WIN32(ERROR_NOT_FOUND)` | 记录失配规则 ID 与 Build 号。后续树更新补齐规则且对应属性写入成功后自动恢复。其他 XAML 或 DWM 错误仍保留 |
| XAML 属性应用失败 | Degraded | 写入失败的 HRESULT | 尝试还原对应元素的原始属性 |
| `HookRegistry` 缺失或 DWM 防回滚钩子组安装失败（如目标/组名已被占用） | `Degraded` | `E_NOINTERFACE` 或挂钩失败 `HRESULT` | 输出 `Warn` 日志；继续启动窗口事件监听并直接应用 DWM 特效（可能被 explorer 重刷回滚），且 `Stop()` 不会误卸载外部已有钩子组 |
| `ShellStateSource` 缺失或订阅失败 | 不单独降级（维持已有健康状态） | 沿用上游状态 | 输出 `Warn` 日志；退回基于 `EnumerateMonitors()` 的静态 `Desktop` 外观 |
| 任一子组件启动硬失败（如单实例冲突、`SetWinEventHook` 失败或内存耗尽） | `Faulted`（由 `FeatureManager` 标记） | 首个失败子组件的 `HRESULT` | 逆序回滚全部已启动子组件；用户先关闭再重新启用开关后可重新尝试启动 |

---

## XAML 布局与还原细节

- 优先沿诊断镜像祖先链中的 XAML Island 窗口识别归属显示器；缺少宿主窗口信息时，仅当 UI 线程唯一对应一个任务栏才应用修改，避免多屏串改。
- 主规则和备选规则按任务栏独立选择，只修改背景填充和分割线的不透明度。系统负责图标布局、托盘显隐和窗口命中区域。
- 旧版形态和几何设置不再读取。各状态的旧模糊值按亚克力处理，保留颜色和独立覆盖选项。
- 选择系统默认或停止功能后恢复原始属性，包括此前由系统样式提供的默认值。

---

## 已知限制（待 B11 实机校准）

1. Build 26300 的背景及边线规则有实机样本覆盖。其他版本的选择器仍需实机校准。
2. XAML 不可用时只能应用外层窗口材质，原生背景可能遮挡透明效果。
3. **钩子降级下的潜在回滚**：当防回滚钩子未能安装进入降级模式时，资源管理器在焦点变化或主题刷新时可能自行重写任务栏 `ACCENT_POLICY`，导致视觉偶尔闪回默认效果。
4. 透明材质互切时的短暂遮罩和开始菜单或搜索联动主屏的策略默认关闭。
5. **系统版本与宿主限制**：仅支持 Windows 11 Build ≥ 22621 的原生 XAML 任务栏，不支持 Windows 10 或被第三方壳层替换的非原生任务栏；与同类任务栏美化软件并行时可能发生挂钩或视觉争抢（由宿主冲突检测提示）。
