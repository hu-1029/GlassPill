# 功能：自绘经典任务栏（v2.x，历史预留，已停用）

> **旧版四个预留模块已停止排期。** 仅保留沿革，不据此开发。见 [R6 正式规划](../../../docs/roadmap/README.md)。

| 项 | 内容 |
|---|---|
| 负责 | 用自绘任务栏替代 Win11 任务栏：不合并按钮、显示文字标签、放到顶部或两侧、小图标、经典右键菜单 |
| 不负责 | 透明等材质效果（复用 `taskbar_transparency` 的设置契约，但**不直接依赖**它的代码，公共逻辑下沉到 `engine/dwm`） |
| 与 `taskbar_transparency` 的关系 | 两者互斥运行，由 `engine/runtime` 的冲突声明保证不会同时启用 |
| 预计用到 | `hook`、`symbols`、`shell`、`dwm`、`xaml`、`runtime` |
