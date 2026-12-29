# GlassPill：对标 StartAllBack 的原生底层架构与云端构建方案（第二版）

> **后续只按 [R6 正式规划](../roadmap/README.md) 执行。** 旧版本号、排期和 B14–B17 的原含义仅供历史追溯，已不列入后续任务。当前实现仍遵循现行模块边界。

## 目标

打造一套**和 StartAllBack 一样原生丝滑**的 Windows 11 外观增强底层框架。

- **重点在底层**：如何进入 explorer、如何挂钩系统内部函数、如何做到零闪烁零卡顿、如何在崩溃时保证安全、如何完全撤销。
- **功能只是插件**：透明任务栏作为第一个模块，用来验证底层；开始菜单、右键菜单、经典任务栏以后都基于同一套底层开发。
- **构建方式**：源码托管在 GitHub 公开仓库，推送后由 **GitHub Actions** 执行云端构建和测试。

已确认的决策：

| 项 | 结论 |
|---|---|
| 产品定位 | 开源 Windows 11 外观增强套件 |
| 支持系统 | 只支持 Windows 11 22H2 及以后（Build ≥ 22621） |
| 首个模块 | 透明任务栏（Win11 原生任务栏 + 居中 + 全透明 / 纯色 / 亚克力 / 模糊 + 按状态切换） |
| 技术栈 | C++20 + C++/WinRT + WIL + Microsoft Detours + CMake + vcpkg |
| 编译 | GitHub Actions 云端编译（账号 `hu-1029` 已登录 gh，权限满足要求） |
| 测试 | 本机（Win10 20H2）不测试，以后在 Win11 上做运行测试 |

---

## 需要你审阅的事项

> [!IMPORTANT]
> **公开仓库** `hu-1029/GlassPill` 的构建产物可在 Actions 页面下载。
> 本机 Git 还没有配置用户名和邮箱，我只在**这个仓库里**设置为 `hu-1029` 和 GitHub 提供的 noreply 邮箱，不改动全局配置。

> [!WARNING]
> **开源合规**：不复制 StartAllBack、TranslucentTB、ExplorerPatcher、Windhawk 的任何代码（后三者含 GPL 协议代码），只参考公开的技术思路，全部代码独立编写。正式发布前核对开源许可证和第三方声明，按[代码签名指南](../releases/signing-guide.md)签署程序和安装包。

> [!NOTE]
> 早期加载机制需要在安装时写入 `HKLM`（需要管理员权限）。这和 StartAllBack 一样，安装时弹一次 UAC 提示，之后日常运行不需要管理员权限。

---

## 一、丝滑的本质：五大底层支柱

StartAllBack 丝滑的原因不是功能写得多好，而是**它在 explorer 内部、在正确的时机、从正确的层次接管了系统**。对应到我们的设计：

| 卡顿或闪烁的根源 | 底层支柱 | 设计 |
|---|---|---|
| 开机先显示默认任务栏，再闪一下变透明 | **① 早期加载** | DLL 在 explorer 创建任务栏**之前**进入进程，第一帧就应用效果 |
| explorer 重置效果，被改回来时闪烁 | **② 源头挂钩** | 直接挂钩系统函数，explorer 根本「改不回去」，不需要事后纠正 |
| 跨进程通信、轮询带来的延迟和占用 | **③ 进程内引擎** | 核心逻辑全部在 explorer 内执行，事件驱动、零轮询，空闲时 CPU 占用为 0 |
| 状态切换生硬 | **④ GPU 动画** | 使用 XAML Composition 和 DWM 自带的过渡动画，与系统动画同一帧节奏 |
| 系统更新后功能失效、崩溃导致任务栏反复重启 | **⑤ 韧性层** | 微软符号解析加特征码兜底；崩溃计数后进入安全模式；所有改动可以完整撤销 |

```mermaid
flowchart TD
    subgraph Explorer["explorer.exe 进程内"]
        Loader["① 早期加载器<br/>GlassLoader.dll（COM 对象，由 explorer 启动时加载）"]
        Runtime["引擎运行时 GlassRuntime<br/>模块管理、设置订阅、崩溃保护"]
        Hook["② 挂钩框架 HookKit<br/>Detours 事务、符号解析、特征码扫描"]
        Xaml["③ XAML 引擎 XamlKit<br/>进程内 TAP、可视树跟踪、④ GPU 动画"]
        M1["模块：透明任务栏"]
        M2["模块：开始菜单（预留）"]
        M3["模块：右键菜单（预留）"]
        M4["模块：经典任务栏（预留）"]
    end
    subgraph UserProc["用户进程"]
        Host["GlassPill.exe<br/>守护、托盘、状态源、兜底注入"]
        Settings["GlassPillSettings.exe<br/>设置中心"]
    end
    Reg[("HKCU\Software\GlassPill")]
    Cache[("%LOCALAPPDATA%\GlassPill<br/>符号偏移缓存、日志")]

    Loader --> Runtime
    Runtime --> Hook
    Runtime --> Xaml
    Runtime --> M1 & M2 & M3 & M4
    M1 --> Hook
    M1 --> Xaml
    Hook <--> Cache
    Settings --> Reg
    Runtime -- "RegNotifyChangeKeyValue 实时订阅" --> Reg
    Host -. "explorer 已经运行时才做兜底注入" .-> Runtime
```

---

## 二、各支柱的技术细节

### ① 早期加载

| 方式 | 时机 | 用途 |
|---|---|---|
| **主方式：ShellServiceObjects** | 把 `GlassLoader.dll` 注册为 COM 服务对象，并登记到 `HKLM\...\Explorer\ShellServiceObjects\{CLSID}`（`AutoStart`）。explorer 启动时会主动加载它，**早于任务栏界面呈现** | 正式安装后的常规路径，没有远程注入，杀毒软件更友好 |
| **兜底方式：外部注入** | 宿主调用 `InitializeXamlDiagnosticsEx(explorerPid, …)` | 刚装好、explorer 已经在运行的情况，**不用重启 explorer** 就能立即生效 |

加载后，引擎在 `DllMain` 里**只做最轻量的工作**（遵守加载器锁规则），真正的初始化放到独立线程，并在任务栏的 XAML 宿主创建时挂入。

> [!NOTE]
> ShellServiceObjects 是否在各 Win11 版本上都早于任务栏首帧，需要在测试阶段逐一校准。万一某个版本时机不够早，备选方案是挂钩 XAML 宿主的创建函数，在第一帧之前同步应用效果。这两套代码都会预先写好。

### ② 挂钩框架 HookKit（整套底层里最核心、最难的部分）

StartAllBack 级别的功能（以后的经典任务栏、开始菜单）都要挂钩 explorer、`Taskbar.View.dll`、`twinui.pcshell.dll` 里**没有公开的内部函数**。这些函数的地址每次系统更新都会变，因此需要三级定位：

```mermaid
flowchart LR
    A["要挂钩的函数<br/>例如 CTaskBand::_HandleXxx"] --> B{"本地缓存<br/>（文件版本 + 哈希）"}
    B -- "命中" --> H["Detours 挂钩"]
    B -- "未命中" --> C["从微软符号服务器下载 PDB<br/>dbghelp + symsrv 解析出偏移"]
    C -- "成功" --> D["写入缓存"] --> H
    C -- "失败（离线或无符号）" --> E["特征码扫描兜底"]
    E -- "成功" --> H
    E -- "失败" --> F["只禁用这一个功能并记录日志<br/>绝不冒险乱挂钩"]
```

- **原子事务**：一个模块的所有挂钩要么全部生效，要么全部回滚（Detours 事务），不会出现「挂了一半」的状态。
- **可撤销**：每个挂钩都登记在 `HookRegistry` 中，模块停止时逆序卸载。
- **线程安全卸载**：卸载时等待所有正在执行的钩子返回（引用计数），之后才释放代码，避免卸载后崩溃。
- **x64 和 ARM64 同时支持**：Detours 原生支持这两种架构。

透明任务栏模块会用到的挂钩：`user32!SetWindowCompositionAttribute`（拦截 explorer 自己重置效果），以及 `dwmapi!DwmSetWindowAttribute`（拦截系统背景材质的设置）。

### ③ 进程内 XAML 引擎 XamlKit

- 在 explorer **进程内部**用自身 PID 调用 `InitializeXamlDiagnosticsEx`，加载我们自己的 TAP 对象（`IObjectWithSite` + `IVisualTreeServiceCallback2`），拿到 `IVisualTreeService3`。
- `VisualTreeTracker` 实时跟踪元素的增删，主屏和副屏任务栏都支持，元素被系统重建时自动重新绑定。
- **元素规则表**（`rules/taskbar_rules.h`）：按类型名、x:Name、父链来匹配目标元素，并区分不同 Build。系统更新后只需修改这一个文件。
- 所有修改都在元素所属的 XAML UI 线程（`DispatcherQueue`）上执行，并且**记录原始值**，便于完整还原。

### ④ 事件驱动与 GPU 动画

- **设置变更**：引擎用 `RegNotifyChangeKeyValue` 直接订阅注册表，设置中心保存后即时生效，不经过宿主中转。
- **状态源**：最大化窗口、开始菜单和搜索的可见性，由 explorer 内部的 `SetWinEventHook`（进程内上下文）加 `DWMWA_CLOAKED` 判断，全部基于事件，没有定时器。
- **过渡动画**：颜色和透明度的切换用 `BrushTransition` 或 Composition 动画（约 167 ms，与系统动效节奏一致）；DWM 层的切换用 `ACCENT_POLICY` 自带的动画参数。
- **性能指标（测试阶段验收）**：空闲 CPU 0%，explorer 内存增量 < 5 MB，状态切换 ≤ 1 帧延迟。

### ⑤ 韧性层

- **崩溃保护**：每次加载时崩溃计数加一，稳定运行 30 秒后清零；连续 3 次失败就进入安全模式（引擎不再加载，托盘提示用户）。安全模式也可以通过启动时按住 Shift 手动触发。
- **异常隔离**：每个模块的入口都包在 SEH 和 C++ 异常保护里，单个模块出错只禁用这个模块，不会拖垮 explorer。
- **版本门槛**：Build < 22621 时整体不加载；某个模块不支持当前 Build 时只跳过这个模块。
- **完全撤销**：禁用或卸载时还原所有 XAML 属性、卸载所有挂钩、恢复 `ACCENT_POLICY`，**不用重启 explorer**。
- **日志**：滚动日志写入 `%LOCALAPPDATA%\GlassPill\logs`，出问题时可以准确定位。

---

## 三、工程目录结构

> [!IMPORTANT]
> 模块划分已经定稿，并落地到仓库中。权威说明见 `docs/architecture/module-map.md`（分层、依赖铁律、每个模块的职责和边界、改动影响速查表）。

```text
D:\Desktop\GlassPill\
├─ src/
│  ├─ base/        L0  core · os · log · ipc · config            （与业务无关）
│  ├─ contracts/   L1  ids · settings · ipc                         （跨进程契约，只有头文件）
│  ├─ engine/      L2  safety · hook · symbols · dwm · shell · xaml · runtime  （explorer 内）
│  ├─ services/    L2  registration · injector · autostart · updater  （用户进程）
│  ├─ ui/          L2  framework                                    （设置中心界面框架）
│  ├─ features/    L3  taskbar_transparency · context_menu · start_menu · explorer_ui · taskbar_classic · _template
│  └─ apps/        L4  loader(GlassLoader.dll) · host(GlassPill.exe) · settings(GlassPillSettings.exe)
├─ tests/           unit（按层镜像）· integration · fixtures
├─ tools/           xaml_dump · sym_probe · check_deps
├─ resources/       icons · i18n(zh-CN, en-US) · version
├─ docs/            architecture · adr · research
├─ installer/wix · scripts · cmake · .github/workflows
```

每个库模块的内部结构统一为 `include/gp/<层>/<模块>/`（公开头文件）和 `src/`（私有实现）。

---

## 四、实施步骤（本次执行范围）

### 阶段 1：仓库与云端流水线
- 在 `D:\Desktop\GlassPill` 执行 `git init`，只在仓库内配置用户名和 noreply 邮箱。
- `.github/workflows/build.yml`：运行在 `windows-latest`（自带 VS 2022 和 Win11 SDK），用 vcpkg 二进制缓存加速；矩阵编译 `x64-release`、`arm64-release`、`x64-debug`；运行 `ctest`；上传 `GlassPill-x64.zip` 和 `GlassPill-arm64.zip`。
- `gh repo create hu-1029/GlassPill --private`，首次提交：`初始化工程骨架与云端构建流水线`。

### 阶段 2：底层核心库
- `base/*`、`contracts/*`、`engine/*`，按上文第二节实现，附带单元测试，并接入 `tools/check_deps` 依赖检查。

### 阶段 3：加载器、宿主与服务
- `apps/loader`（COM 服务对象，提供 `DllRegisterServer` / `DllUnregisterServer`）。
- `services/registration`、`services/injector`、`services/autostart`。
- `apps/host`（托盘、兜底注入、守护 explorer 重启、安全模式）。

### 阶段 4：第一个模块：透明任务栏
- 实现四种效果和状态切换，验证底层框架是否好用。

### 阶段 5：设置中心与文档
- `ui/framework` + `apps/settings`（Win32 原生设置界面），以及 `docs/` 下的架构文档。
- 每个阶段完成后都提交（中文提交信息）并推送，**以云端编译通过作为阶段完成的标准**。

---

## 五、后续路线图（不在本次范围内）

```mermaid
flowchart LR
    V1["v0.1 底层框架<br/>+ 透明任务栏（本次）"] --> V2["v0.2 Win11 实机校准<br/>加载时机、元素规则、性能"]
    V2 --> V3["v0.3 安装包、EV 签名<br/>自动更新"]
    V3 --> V4["v0.4 经典右键菜单"]
    V4 --> V5["v0.5 经典开始菜单"]
    V5 --> V6["v1.0 开源合规<br/>正式发布"]
    V6 --> V7["v2.x 资源管理器美化<br/>自绘经典任务栏"]
```

---

## 验证计划

### 自动化验证（GitHub Actions 云端）
每次推送都会自动执行：
```text
cmake --preset <x64-release | arm64-release | x64-debug>
cmake --build --preset <同上>
ctest --preset x64-release --output-on-failure
dumpbin /exports GlassLoader.dll   # 确认导出了 DllGetClassObject / DllRegisterServer 等函数
```
验收标准：
1. 三个构建全部通过，`/W4` 下零警告（警告视为错误）。
2. 单元测试全部通过。
3. 产物齐全且可以下载：`GlassPill.exe`、`GlassLoader.dll`、`GlassPillSettings.exe`。
4. 本机用 `gh run watch` 查看云端结果，失败时我会自动拉取日志并修复，直到通过。

### 以后的人工验证（Win11 测试阶段）
- 开机零闪烁、四种效果、状态切换的丝滑度，以及多显示器和 DPI 变化。
- explorer 重启自愈、安全模式、完全撤销。
- 性能指标：空闲 CPU 0%，内存增量 < 5 MB。

### 收尾
- 清理临时文件，输出 `walkthrough.md`。
