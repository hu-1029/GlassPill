# 功能：透明任务栏（v0.1）

| 项 | 内容 |
|---|---|
| 负责 | 让 Win11 原生任务栏（主屏和副屏）呈现透明、RGBA 纯色、亚克力、模糊效果，并按状态（桌面、窗口最大化、开始菜单、搜索）自动切换 |
| 不负责 | 任务栏布局、图标、按钮行为（属于以后的 `taskbar_classic`） |
| 支持 Build | ≥ 22621（22H2 / 23H2 / 24H2 / 25H2，测试阶段逐一校准） |
| 用到的引擎能力 | `xaml`（隐藏背景元素）、`dwm`（ACCENT_POLICY）、`hook`（拦截 explorer 重置效果）、`shell`（状态事件、窗口定位）、`runtime`（生命周期） |
| 设置契约 | `src/contracts/settings/taskbar_transparency.h` |
| 设置页 | `src/apps/settings/pages/taskbar_transparency/` |

## 内部结构（规划）

| 文件 | 职责 |
|---|---|
| `src/feature.cpp` | 实现 IFeature，组装下面各部分 |
| `src/accent_controller.cpp` | DWM 层效果，以及对 `SetWindowCompositionAttribute` 的拦截 |
| `src/xaml_background.cpp` | XAML 层背景和分割线的隐藏与着色 |
| `src/state_machine.cpp` | 状态 → 效果的映射与过渡 |
| `rules/taskbar_rules.h` | 各 Build 的 XAML 元素匹配规则（系统更新时只改这里） |
