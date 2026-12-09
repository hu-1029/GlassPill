# L2 ui：设置中心界面框架

| 模块 | 负责 | 不负责 |
|---|---|---|
| `framework` | 窗口外壳、左侧导航、通用控件（开关、滑块、取色器、下拉框）、深浅色主题、DPI 适配、多语言加载 | 任何具体设置页（在 `apps/settings/pages/`） |

只能依赖 `base`。只供 `apps/settings` 使用，绝不进入 explorer。
