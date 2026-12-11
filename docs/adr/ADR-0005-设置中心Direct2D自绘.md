# ADR-0005：设置中心采用 Direct2D / DirectWrite 自绘而非 WinUI 3

- **状态**：已采纳
- **日期**：2026-12-11
- **关联步骤**：B10

---

## 背景

`GlassPillSettings.exe` 是面向最终用户的可视化设置中心，需要具备 Windows 11 原生现代观感（Mica 背景材质、深浅色主题实时跟随、圆角卡片、平滑动效、高 DPI 清晰渲染、中英双语切换与基本无障碍支持）。在选定桌面 UI 技术栈时，面临 WinUI 3（Windows App SDK）、WebView2、传统 Win32 控件以及 Direct2D / DirectWrite 自绘等多种选择。

GlassPill 定位为**小巧、秒开、零外部依赖的商业级系统工具**（对标 StartAllBack 仅数 MB 安装包与瞬时响应体验），因此对分发体积、冷启动速度及运行时依赖有着严苛要求。

---

## 决策

设置中心底层框架（`L2 ui/framework`）采用 **纯原生 Win32 窗口 + Windows 11 DWM Mica 材质 + Direct2D / DirectWrite 自绘渲染**，由 `apps/settings`（`GlassPillSettings.exe`）组装各功能设置页：

1. **轻量级现代 UI 控件库**：在 `src/ui/framework/src/` 内封装窗口外壳（Mica、自定义标题栏、深浅色自动同步）、左侧导航、开关、滑块、RGBA 取色器、下拉选择、Per-Monitor V2 DPI 缩放与 UI Automation（UIA）无障碍基础接口。
2. **第三方渲染库严格隔离（R8）**：Direct2D（`d2d1*`）与 DirectWrite（`dwrite*`）头文件仅允许出现在 `src/ui/framework/src/` 中，且 `ui/framework` 与 `engine/*` 完全隔离（R3），绝不进入 `explorer.exe`。
3. **单一静态链接 EXE**：与项目其余组件一致使用静态 CRT（`/MT`），仅依赖 Windows 11 系统自带的 `d2d1.dll`、`dwrite.dll`、`dwmapi.dll`，无任何外部框架运行时。

---

## 后果

### 正面影响

- **安装包极致小巧**：`GlassPillSettings.exe` 体积控制在数百 KB 至 1–2 MB 级别，无需捆绑数十至上百 MB 的 Windows App SDK 运行时。
- **冷启动毫秒级响应**：无 .NET CLR / XAML 宿主 / 浏览器内核启动开销，点击托盘「设置」即可瞬时弹出且内存占用极低。
- **零运行时依赖故障**：彻底避免用户机器缺失 Windows App Runtime、Edge WebView2 或 VC++ Redistributable 导致设置中心无法打开的售后问题。
- **视觉可控度 100%**：实时预览任务栏胶囊形态、RGBA 透明度滑块与取色器交互可实现与系统同帧率的 GPU 硬件加速绘制。

### 负面影响与权衡

- **控件与布局需自行构建与维护**：需要自行实现滚动容器、焦点导航、文本输入/选区、高对比度与 UIA 无障碍 Provider（已在 B10 规划中拆分为独立步骤逐一落透）。
- **不支持 XAML 可视化设计器**：界面布局以声明式 C++ 代码构建，但对于结构规整的设置中心页面反而更利于 AI 精确编写与审查。

---

## 备选方案

| 方案 | 未采用原因 |
|---|---|
| **WinUI 3（Windows App SDK）** | 自包含打包会使单程序体积暴涨 60–120 MB 以上（且 ARM64/x64 双份更大），框架依赖模式又强迫用户预装对应版本 Windows App Runtime；冷启动速度与内存占用均远不如原生 Direct2D。 |
| **WebView2（HTML/CSS/JS）** | 启动一个 Chromium 渲染进程内存动辄 80–150 MB，打开存在白屏/加载延迟，与轻量级原生系统增强套件的商业定位背道而驰。 |
| **传统 Win32 Common Controls（ComCtl32）** | 原生控件在深色模式、Mica 背景透传、自定义圆角卡片、RGBA 取色器与现代 Win11 Fluent 视觉一致性上局限极大，难以达到商业级审美水准。 |
| **Qt / Electron** | 体积庞大、引入额外许可合规成本（LGPL/商业授权）或重型运行时，不符合原生轻量定位。 |
