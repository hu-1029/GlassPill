# 功能：透明任务栏（v0.1）

| 项 | 内容 |
|---|---|
| 负责 | 让 Win11 原生任务栏（主屏和副屏）在标准全宽、Mac 风格单椭圆悬浮胶囊 Dock、双椭圆分段胶囊三种形态间自由切换，呈现透明、RGBA 纯色、亚克力、模糊效果，并按状态（桌面、窗口最大化、开始菜单、搜索、任务视图）自动切换 |
| 不负责 | 任务栏布局、图标、按钮行为（属于以后的 `taskbar_classic`） |
| 支持 Build | ≥ 22621（22H2 / 23H2 / 24H2 / 25H2，测试阶段逐一校准） |
| 用到的引擎能力 | `xaml`（背景元素隐藏与胶囊包裹）、`dwm`（`ACCENT_POLICY` 与 HostBackdrop）、`hook`（拦截 explorer 重置效果）、`shell`（状态事件、窗口定位）、`runtime`（生命周期） |
| 设置契约 | `src/contracts/settings/include/gp/contracts/settings/taskbar_transparency.h` |
| 设置页 | `src/apps/settings/pages/taskbar_transparency/` |

## 内部结构

| 文件 | 职责 |
|---|---|
| `CMakeLists.txt` | 构建静态库 `gp_feature_taskbar_transparency`（别名 `gp::feature_taskbar_transparency`） |
| `include/gp/features/taskbar_transparency/factory.h` | 唯一公开头文件，暴露 `CreateTaskbarTransparencyFeature()` 工厂函数 |
| `src/feature.cpp` | 实现 `IFeature`（`Info`、`IsEnabledInSettings`、`Start`、`Stop`、`OnSettingsChanged`），组装各子组件 |
| `src/settings_model.h` / `src/settings_model.cpp` | `TransparencySettings` 纯数据结构与 `LoadSettings()`（含形态、胶囊参数与 `Override` 继承解析） |
| `src/accent_controller.h` / `src/accent_controller.cpp` | 枚举本进程任务栏并监听窗口创建与销毁，通过原子快照拦截 DWM 重置，合并胶囊圆角区域实现空白区点击穿透 |
| `rules/dwm_rules.h` | 合成属性的 IAT 模块与导入名。两个导入无法同时挂钩时回退至函数入口 |
| `src/xaml_background.h` / `src/xaml_background.cpp` | 按宿主窗口分派背景、分割线和托盘动作，监听内容和圆角背景的实际尺寸，逐帧同步物理命中区，启动 5 秒后检查规则命中 |
| `src/state_machine.h` / `src/state_machine.cpp` | 纯逻辑状态机：`ResolveState` 优先级决议、`EffectFor` 继承映射、`EffectiveShapeFor` 胶囊展开规则与 `TransparencyStateMachine` 多显示器增量变化计算（全屏冻结） |
| `src/transition_coordinator.h` / `src/transition_coordinator.cpp` | 按显示器编排 DWM、XAML 和命中区交接。等待 UI 动画组释放，打断时废弃旧回调，重建或显示参数变化时直接同步目标 |
| `rules/taskbar_rules.h` | 按 Windows Build 分组（22621/22631 与 26100+）的任务栏 XAML 元素匹配规则草案（待 B11 实机校准） |

## XAML 布局与还原

优先按诊断树中的 XAML Island 窗口识别显示器。缺少窗口信息时，仅当 UI 线程唯一对应一个任务栏才应用修改。主规则和备选规则按任务栏独立选择。两组都未命中的规则会写入警告并上报 `Degraded`。

胶囊依赖承载区所在的 Grid。引擎在内容下方放置不参与测量和输入的圆角 Border，图标增减不会被固定宽度锁住。单胶囊模式保留托盘自身的悬停热区，移出后等待 450 毫秒再淡出。切回全宽时撤掉独立背景并恢复原始属性，包括由样式控制的未设置值。真实控件层级、悬停热区及多屏缩放在 B11 校准。
