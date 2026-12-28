# GlassPill 隐私说明 / Privacy notice

## 简体中文

GlassPill 在本机调整 Windows 11 任务栏外观。程序没有自建遥测或崩溃报告上传服务。**自动检查更新默认开启，可在设置中心 → 关于 → 软件更新中关闭。导出诊断信息只会在桌面生成文件。**

### 什么时候联网

| 场景 | 连接和用途 | 如何控制 |
| --- | --- | --- |
| 系统符号 | 功能需要定位系统模块且本地没有可用符号时，宿主可自动向 `https://msdl.microsoft.com/download/symbols` 请求 PDB。路径包含 PDB 文件名、GUID 和 Age，用来选择匹配版本。下载的符号和解析结果缓存在本机。 | 缓存命中时复用。此请求独立于更新开关，当前没有单独的符号下载开关。离线时依赖这些符号的功能可能不可用。 |
| 版本检查 | 宿主启动约 5 分钟后检查是否到期，通常每 24 小时最多尝试一次。默认通过 HTTPS 读取 [GitHub Releases 更新清单](https://github.com/hu-1029/GlassPill/releases/latest/download/manifest.json)，在本机比较版本、Windows 内部版本和架构。 | 关闭“自动检查更新”可阻止后续后台检查。“检查更新”仍可手动使用。检查本身不下载 MSI。 |
| 下载并更新 | 用户点击“下载并更新”后，设置中心向清单指定的 HTTPS 地址请求对应架构的 MSI，核对大小、SHA-256、签名和发布者，复核后启动 Windows Installer。Windows 在验证证书时可能联网检查吊销状态。 | 未配置受信任发布者的版本只能检查更新。 |

这些请求由宿主或设置中心发起。加载到 Explorer 的 GlassLoader 不自行联网。服务器、下载重定向服务和代理可能看到 IP 地址、请求时间、目标路径和客户端标识。上述请求不附带设置、日志或诊断包。自行编译的版本可以指定其他更新清单地址。

### 本机数据与保留

- 设置、语言、任务栏样式、安全模式状态、上次更新检查时间和可用更新提示保存在 `HKCU\Software\GlassPill`。MSI 在计算机范围注册 COM 和 ShellServiceObjects。正常交互式首次安装会尝试为当前用户创建登录任务，可在“常规”中关闭。
- 为调整显示和判断兼容性，程序在本机读取任务栏元素、窗口和显示器状态，检查相关进程与 Explorer 加载的模块。宿主和引擎通过本机会话内的共享内存及事件交换状态和命令。
- 当前用户的 `%LOCALAPPDATA%\GlassPill\` 下，`cache` 保存符号请求和偏移缓存，`symbols` 保存 PDB，`logs` 保存轮转日志和诊断快照，`crashes` 保存可能含地址、线程号及最近日志的异常文本，`updates` 可能保留已下载的安装包。
- 独立卸载会尝试移除执行卸载用户的登录任务，清理其 `cache` 和 `symbols`，默认保留设置和日志。选择“彻底删除个人设置与日志”或指定 `PURGE_USER_DATA=1` 还会清理该用户的注册表设置和 `logs`。升级保留用户数据。卸载不会主动清除 `crashes`、`updates`、桌面诊断包或其他用户的数据。如需删除，请在退出程序且安装或更新结束后检查对应用户的文件。

### 导出前后

通过托盘“导出诊断信息”、设置中心或 `GlassPill.exe /export-diagnostics` 触发时，宿主将 `GlassPill-Diagnostics-*.zip` 写到当前用户桌面。包内可能包含 Windows 和应用版本、显示器尺寸和 DPI、注册状态、冲突软件名称、已知设置、进程号、功能状态与错误、日志和异常文本。引擎可响应时还可能包含挂钩模块与偏移、XAML 规则命中数和窗口状态。部分信息不可用时仍可能生成不完整的包。

导出会尝试替换用户名、用户目录名和计算机名，仍可能残留路径、软件名称或其他可识别信息。**请解压检查后再决定是否分享。** 若桌面由 OneDrive 等服务同步，文件可能按其设置同步。可自行删除本地和同步副本。

## English

GlassPill customizes the Windows 11 taskbar locally. It has no telemetry or automatic crash-report upload service. **Automatic update checks are on by default. Turn them off in Settings → About → Software updates. Exporting diagnostics creates a file on your desktop.**

### Network access

| Trigger | Destination and purpose | Your choices |
| --- | --- | --- |
| System symbols | If a feature needs system module information and usable symbols are missing, the host may fetch a matching PDB from `https://msdl.microsoft.com/download/symbols`. The request path contains the PDB name, GUID and age. Symbols and resolved offsets are cached locally. | Cached symbols are reused. This is independent of updates and has no separate switch. Features that need uncached symbols may be unavailable offline. |
| Update checks | About five minutes after startup, the host checks whether an attempt is due, normally at most once every 24 hours. It fetches the [GitHub Releases manifest](https://github.com/hu-1029/GlassPill/releases/latest/download/manifest.json) over HTTPS and compares versions, OS build and architecture locally. | Disable **Check automatically** to stop future background checks. **Check for updates** still works manually. A check does not download an installer. |
| Download and update | After you choose this action, Settings fetches the matching MSI from the HTTPS address in the manifest, checks size, SHA-256, signature and publisher, then rechecks it before launching Windows Installer. Windows may contact certificate revocation services. | Builds without a configured trusted publisher only support checking for updates. |

The host and Settings make these requests. GlassLoader does not initiate network connections inside Explorer. Servers, redirect destinations and proxies may observe your IP address, request time, path and client identifier. The requests do not include your settings, logs or diagnostic archive. Custom builds may use another manifest URL.

### Local data and retention

- `HKCU\Software\GlassPill` holds preferences, language, taskbar styles, safe-mode state, the last update attempt and update hints. The MSI registers COM and ShellServiceObjects machine-wide. A normal interactive first install attempts to create a per-user logon task. You can disable it under General.
- GlassPill reads taskbar elements, window and display state, running processes and modules loaded in Explorer locally for styling and compatibility checks. Shared memory and events carry status and commands within the local session.
- Under `%LOCALAPPDATA%\GlassPill\`, `cache` holds symbol requests and offsets, `symbols` holds PDBs, `logs` holds rotating logs and diagnostic snapshots, `crashes` holds exception text that can include addresses, thread IDs and recent logs, and `updates` may retain downloaded installers.
- A standalone uninstall attempts to remove the invoking user's logon task, `cache` and `symbols`. By default it retains preferences and logs. Selecting the option to delete settings and logs or passing `PURGE_USER_DATA=1` also removes that user's registry settings and `logs`. Upgrades preserve user data. Uninstall does not explicitly remove `crashes`, `updates`, desktop exports or other users' data. Review and delete remaining files after exiting GlassPill and completing any installation or update.

### Diagnostic exports

When requested from the tray, Settings or `GlassPill.exe /export-diagnostics`, the host writes `GlassPill-Diagnostics-*.zip` to your desktop. It can contain OS and app versions, display sizes and DPI, registration status, conflicting software names, known preferences, process IDs, feature states and errors, logs and crash text. A responsive engine may also supply hook modules and offsets, XAML rule hit counts and window state. The archive can be partial.

The exporter attempts to redact user, profile folder and computer names. Paths, software names and identifying details may remain. **Unpack and review the files before sharing.** Desktop sync providers such as OneDrive may copy the file according to your settings. You can delete both local and synced copies.
