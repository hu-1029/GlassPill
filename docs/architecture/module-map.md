# 模块地图与依赖规则

> **后续只按 [R6 正式规划](../roadmap/README.md) 执行。** 旧版本号、排期和 B14–B17 的原含义仅供历史追溯，已不列入后续任务。当前实现仍遵循现行模块边界。

> 本文件是 GlassPill 模块划分的**唯一权威说明**。新增或调整模块必须先修改本文件。
> 目标：**改动任何一个模块，影响范围都是可预知、可控的**。

## 一、分层总览

```mermaid
flowchart TD
    subgraph L4["L4 apps：可执行入口（只做组装，不写业务）"]
        loader["apps/loader<br/>GlassLoader.dll（explorer 内）"]
        host["apps/host<br/>GlassPill.exe"]
        settingsApp["apps/settings<br/>GlassPillSettings.exe"]
        desktop["apps/desktop<br/>GlassPillDesktop.exe（预登记，按需）"]
    end
    subgraph L3["L3 features：功能模块（彼此完全隔离）"]
        f1["taskbar_transparency"]
    end
    subgraph L2E["L2 engine：explorer 内基础设施"]
        runtime["runtime"] --> safety["safety"]
        hook["hook"] --> safety
        xaml["xaml"] --> safety
        symbols["symbols"]
        dwm["dwm"]
        shell["shell"]
    end
    subgraph L2S["L2 services / ui：用户进程侧"]
        services["独立服务（含预登记服务）"]
        registration["services/registration"]
        ui["ui/framework"]
        view["ui/desktop（预登记）"] --> ui
    end
    subgraph L1["L1 contracts：跨进程契约（唯一共享真相）"]
        contracts["ids / settings / ipc"]
    end
    subgraph L0["L0 base：与业务无关的基础库"]
        base["core / os / log / ipc / config / pe / i18n / math（预登记）"]
    end

    loader --> runtime
    loader --> f1
    loader --> registration
    f1 --> L2E
    host --> services
    settingsApp --> ui
    settingsApp --> services
    desktop --> view & ui & services & contracts & base
    view --> base
    registration --> contracts
    L2E --> contracts
    services --> contracts
    contracts --> base
    ui --> base
    L2E --> base
    services --> base
```

图中箭头表示允许的编译依赖，省略部分向下引用。跨进程仅交换契约值。预登记节点没有构建目标，移去它们即为现有三入口图。详见 [B00-S1 决策与验证](module-boundary.md)。

## 二、依赖铁律（静态检查、代码复核与运行验收）

| # | 规则 | 原因 |
|---|---|---|
| R1 | **只能向下依赖**：L4 → L3 → L2 → L1 → L0，禁止反向或越级回调 | 改底层不影响上层接口时，上层无需改动 |
| R2 | **功能模块之间禁止互相依赖**（feature A 不能 include feature B） | 改一个功能绝不会影响另一个功能 |
| R3 | **engine 与 services/ui 互不依赖**（一个运行在 explorer 里，一个运行在用户进程里） | 进程边界清晰，避免把 UI 代码拖进 explorer |
| R4 | **跨进程通信只能通过 contracts**（设置键名、IPC 结构、对象名称） | 两端只认契约，内部实现可以随便改 |
| R5 | **只能 include 其他模块 `include/gp/...` 下的公开头文件**，`src/` 是私有实现 | 改私有实现零影响 |
| R6 | **apps 只做组装**：创建对象、连线、进入消息循环，不写业务逻辑 | 业务都在可测试的库里 |
| R7 | **contracts 只能新增、不能改动已发布的字段**；需要变更时升级版本号并保留旧版本 | 新旧版本的宿主和引擎可以共存，升级不崩溃 |
| R8 | 第三方依赖只能出现在指定模块：Detours → `engine/hook`；dbghelp、WinHTTP → `services/symbol_resolver`（以及以后的 `services/updater`）；C++/WinRT XAML → `engine/xaml`；Direct2D / DirectWrite → `ui/framework` | 替换第三方库时只改一个模块 |
| R9 | **explorer 内禁止联网、禁止显示界面、禁止长时间阻塞**；这类工作一律交给用户进程（宿主）完成 | explorer 卡一下，用户就能感觉到 |

## 三、模块职责总表

### L0 base：与业务无关，可以拿到任何项目复用

| 模块 | 负责 | 不负责 | 产物 |
|---|---|---|---|
| `base/core` | 错误处理（HRESULT、Result）、字符串转换、作用域守卫、断言 | 任何 Windows Shell 知识 | 静态库 `gp_base_core` |
| `base/os` | 真实系统版本（RtlGetVersion）、进程和模块枚举、路径、注册表读写封装、文件版本信息 | 判断「某功能是否支持」（由功能自己判断） | `gp_base_os` |
| `base/log` | 分级滚动日志、按模块打标签、崩溃时刷盘 | 日志上报 | `gp_base_log` |
| `base/ipc` | 共享内存、命名事件、命名管道的**通用**封装 | 具体消息内容（在 contracts/ipc 里） | `gp_base_ipc` |
| `base/config` | 设置存储引擎：类型化读写、变更订阅（RegNotifyChangeKeyValue）、版本迁移框架 | 具体有哪些设置项（在 contracts/settings 里） | `gp_base_config` |
| `base/pe` | PE 文件解析（节、导入导出表、PDB 身份）、模块身份标识、特征码扫描、符号偏移缓存与符号请求文件的编解码（explorer 内引擎和宿主**共用**） | 联网下载、解析 PDB | `gp_base_pe` |
| `base/i18n` | 多语言 JSON 解析、嵌入 RCDATA 资源读取、系统语言自动推导、缺失键回退与轻量词条查询（供 `ui/framework` 与宿主共用） | 任何界面控件或业务文案硬编码 | `gp_base_i18n` |
| `build_version`（生成物） | 由 `resources/version/version.json` 生成的 `gp/version.h`，任何层都可以依赖，视为 L0 | — | `gp_build_version` |

### L1 contracts：多个进程共享的「法律条文」，只有头文件

| 模块 | 负责 | 修改它会影响谁 |
|---|---|---|
| `contracts/ids` | CLSID、互斥体、事件、共享内存名称、注册表根路径、产品名和版本号 | 所有二进制，所以名称一旦发布就**冻结** |
| `contracts/settings` | **每个功能一个文件**：设置键名、类型、默认值、取值范围 | 只影响对应的功能模块和它的设置页 |
| `contracts/ipc` | 宿主 ↔ 引擎的共享状态结构、消息定义（带版本号） | 宿主和加载器，遵守规则 R7 |

### L2 engine：只在 explorer 进程内运行

| 模块 | 负责 | 不负责 | 依赖 |
|---|---|---|---|
| `engine/safety` | 崩溃计数、安全模式、SEH 和 C++ 异常隔离（`GuardedCall`）、看门狗 | 发生崩溃之后的业务恢复 | base, contracts |
| `engine/hook` | Detours 封装、**原子挂钩事务**、`HookRegistry` 统一登记和逆序卸载、钩子引用计数保证卸载安全 | 函数地址从哪来（由 symbols 提供） | safety, base |
| `engine/symbols` | explorer 内的符号定位调度：等待目标模块加载 → 查本地偏移缓存 → 未命中时向宿主发出符号请求并异步等待 → 特征码兜底；返回地址或「找不到」 | 挂钩本身、联网、解析 PDB（R9） | safety, runtime, base, contracts |
| `engine/dwm` | `ACCENT_POLICY`、`DwmSetWindowAttribute`、背景材质等 DWM 未公开和公开接口的类型化封装 | 什么时候应用、用什么效果（由功能决定） | base, contracts |
| `engine/shell` | 定位任务栏窗口（主屏和副屏）、开始菜单和搜索窗口；状态事件源（最大化、开始菜单、搜索、显示器、DPI 变化） | 状态变化后怎么处理 | safety, runtime, base, contracts |
| `engine/xaml` | 进程内 TAP、可视树跟踪、**元素规则引擎**（按 Build 匹配）、属性修改并记录原值、UI 线程调度、过渡动画工具 | 具体修改哪些元素（规则由功能提供） | safety, runtime, hook, base, contracts |
| `engine/runtime` | 定义 `IFeature` 接口、功能注册表、生命周期（按依赖启停）、**功能互斥声明**（例如两个任务栏功能不能同时启用）、设置订阅分发、全局开关 | 任何具体功能 | safety, base, contracts |

### L2 services：只在用户进程内运行（宿主、设置中心、安装包）

| 模块 | 负责 | 使用者 |
|---|---|---|
| `services/registration` | 注册和反注册早期加载器（COM 加 ShellServiceObjects）、检测注册状态 | 安装包、宿主、设置中心 |
| `services/symbol_resolver` | 响应引擎的符号请求：从微软符号服务器下载 PDB（WinHTTP）、用 dbghelp 解析出偏移、写入偏移缓存 | 宿主、`tools/sym_probe` |
| `services/injector` | 兜底注入（`InitializeXamlDiagnosticsEx`）、查找任务栏所属的 explorer 进程 | 宿主 |
| `services/displays` | 读取活动路径，统一屏幕键、物理边界、工作区、DPI 与刷新率；只依赖 contracts 和 base | 宿主发布 DisplaySnapshot，engine/shell 仅从契约读取 |
| `services/autostart` | 宿主开机自启（用户级计划任务） | 宿主、设置中心 |
| `services/updater` | （以后）检查更新、下载、校验签名、替换文件 | 宿主 |
| `services/licensing` | （以后）授权、激活、试用期 | 宿主、设置中心 |

### L2 ui：用户进程的界面

| 模块 | 负责 | 不负责 |
|---|---|---|
| `ui/framework` | Direct2D / DirectWrite 自绘界面框架：窗口外壳（Mica）、导航栏、通用控件（开关、滑块、取色器、下拉框）、深浅色主题、DPI 适配、无障碍、多语言加载 | 任何具体设置页 |

### L3 features：每个功能一个独立模块

| 模块 | 版本 | 说明 |
|---|---|---|
| `features/_template` | — | 新功能的模板，复制后改名即可 |
| `features/taskbar_transparency` | v0.1 | 透明任务栏按状态切换系统默认、透明、纯色和亚克力 |
| `features/context_menu` | 历史预留，已停用 | 经典右键菜单 |
| `features/start_menu` | 历史预留，已停用 | 经典开始菜单 |
| `features/explorer_ui` | 历史预留，已停用 | 资源管理器美化 |
| `features/taskbar_classic` | 历史预留，已停用 | 自绘经典任务栏（不合并按钮、置顶等） |

每个功能模块的内部结构统一为：

```text
features/<名称>/
├─ README.md          # 职责、用到的引擎能力、支持的 Build
├─ CMakeLists.txt
├─ rules/             # 与系统版本相关的数据：XAML 元素规则、符号名、特征码（系统更新时只改这里）
└─ src/
   ├─ feature.cpp     # 实现 IFeature：Start / Stop / OnSettingsChanged / IsSupported
   └─ ...             # 功能内部的私有实现
```

### L4 apps：可执行文件入口

| 模块 | 产物 | 负责 | 运行位置 |
|---|---|---|---|
| `apps/loader` | `GlassLoader.dll` | COM 服务对象入口、TAP 类工厂、启动 runtime、**`feature_list.cpp` 是唯一登记所有功能的地方** | explorer.exe |
| `apps/host` | `GlassPill.exe` | 托盘、守护 explorer 重启、调用兜底注入、安全模式提示 | 用户进程 |
| `apps/settings` | `GlassPillSettings.exe` | 设置中心窗口；`pages/<功能>/` 下每个功能一个设置页 | 用户进程 |

### R6 预登记（先定边界，按各自步骤交付）

| 模块 | 职责 | 可依赖 |
|---|---|---|
| `base/math` | B00-S6 插值、颜色与几何，只处理数值 | 纯计算标准头与模块自身，不引入系统界面 |
| `services/profile`、`services/activity`、`services/session`、`services/catalog` | 配置事务、活动策略、桌面会话、应用目录 | 各自只连 contracts 和 base |
| `services/desktop_icons`、`services/dock`、`services/zones`、`services/widgets`、`services/wallpaper`、`services/themes` | 图标、程序坞、分区、组件、壁纸、主题的数据与业务 | 各自只连 contracts 和 base，不互引，不取得网络库所有权 |
| `ui/desktop` | 只消费视图值，设备与绘制留在框架 | ui/framework 和 base |
| `apps/desktop` | 按需组装服务与视图，运行消息循环 | ui/desktop、ui/framework、services、contracts 和 base |

增加 `src/<层>/<模块>` 前先更新本表与依赖白名单，目标通配符仅匹配已登记项。设置中心只用 ui/framework。Loader 沿用注册库和 TAP 入口的既有例外，不向其他服务或桌面视图扩展。停用的功能目录不接入 Loader。

## 四、改动影响速查表

| 你要做的事 | 需要改的地方 | 不会受影响的 |
|---|---|---|
| 新增原生功能 | 登记边界与契约，按需实现独立 feature 并在 Loader 组装。实际执行、异常和恢复验收后才写设置页，联调通过才开放 | 其他功能、engine、base |
| 修改某个功能的行为 | 只改 `features/<功能>/src/` | 其他所有模块 |
| Windows 更新后某个功能失效 | 只改 `features/<功能>/rules/` | 代码逻辑不动 |
| 给某个功能新增设置项 | `contracts/settings/<功能>.h`（只新增）+ 功能 + 它的设置页 | 其他功能和设置页 |
| 更换挂钩库（例如换掉 Detours） | 只改 `engine/hook/src/` | 所有功能（它们只用 `gp/engine/hook` 接口） |
| 改设置界面的风格 | 只改 `ui/framework` | explorer 内的一切 |
| 改安装和注册方式 | 只改 `services/registration` + `installer/` | explorer 内的一切 |

## 五、命名规范

| 对象 | 规范 | 示例 |
|---|---|---|
| 目录 | 小写加下划线 | `taskbar_transparency` |
| 命名空间 | `gp::<层>::<模块>` | `gp::engine::hook`、`gp::features::taskbar_transparency` |
| 公开头文件路径 | `include/gp/<层>/<模块>/xxx.h`，引用写作 `#include <gp/engine/hook/hook_registry.h>` | — |
| CMake 目标 | `gp_<层>_<模块>` | `gp_engine_hook`、`gp_feature_taskbar_transparency` |
| 测试目录 | `tests/unit/<层>/<模块>/` | `tests/unit/engine/symbols/` |

## 六、仓库其他目录

| 目录 | 负责 |
|---|---|
| `tests/unit` | 单元测试（纯逻辑，CI 上运行），按层镜像 src |
| `tests/integration` | 集成测试（需要 Win11 真机或虚拟机，以后再做） |
| `tests/fixtures` | 测试数据（导出的 XAML 树样本、PE 文件片段） |
| `tools/xaml_dump` | 开发工具：在 Win11 上导出任务栏 XAML 树，用来校准 rules |
| `tools/sym_probe` | 开发工具：验证某个系统版本上的符号解析结果 |
| `tools/check_deps` | CI 工具：检查 include 方向是否违反依赖铁律 |
| `tools/smoke` | 工具链健康检查程序：验证编译器和第三方库可用 |
| `tools/license_gen` | （以后）离线签发授权码，私钥永不入库 |
| `docs/roadmap` | **构建规划书**：板块、步骤、执行指令与进度 |
| `docs/testing` | Win11 测试环境与测试矩阵 |
| `docs/releases` | 各版本发布说明（中文） |
| `resources/icons` | 图标 |
| `resources/i18n` | 多语言字符串（zh-CN、en-US） |
| `resources/version` | 版本号和 VERSIONINFO 模板（所有二进制共用） |
| `installer/wix` | 安装包（以后） |
| `scripts` | 开发和发布辅助脚本 |
| `cmake` | CMake 公共模块（编译选项、gp_add_module 等函数） |
| `docs/architecture` | 架构文档（包括本文件） |
| `docs/adr` | 架构决策记录：每个重大决策一篇，写清楚为什么这么做 |
| `docs/research` | 逆向调研记录（各个 Build 的 XAML 树、符号变化） |
| `.github/workflows` | 云端编译流水线 |
