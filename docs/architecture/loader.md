# GlassLoader 的启动与关闭

同一份 `GlassLoader.dll` 提供 Shell 服务对象和 XAML 诊断插件（TAP）两个 COM 类。两条路径遵循 [ADR-0003](../adr/ADR-0003-早期加载机制.md)。`DllMain` 保存模块句柄并关闭线程通知。B11-S4 经用户批准，在进程附加入口额外读取一次 QPC 到静态存储。日志、启动、挂入和关闭都在加载器锁之外进行。见[首帧测量口径](../research/early-load-timing.md)。

## 两条入口

| 场景 | 触发点 | 运行时记录的来源 |
| --- | --- | --- |
| Explorer 启动时加载 Shell 服务对象 | `CLSID_GlassLoaderShellService` 的 `IOleCommandTarget::Exec(SSOCMDID_OPEN)` 调用 `StartFromShellService()` | `ShellServiceObject` |
| 桌面已运行，宿主通过 XAML 诊断接口请求加载 | `DllGetClassObject(CLSID_GlassXamlTap)` 成功取得工厂后调用 `StartFromInjection(connection)` | `Injected` |

1. 两条路径都检查进程名、Shell 窗口或主任务栏归属以及最低系统 Build。仅在 SSO 早期两个窗口都不存在时，允许无额外命令行参数的 explorer.exe 通过。拒绝时 OPEN 仍返回 `S_OK`，TAP 工厂仍可交付，既不启动运行时也不固定 DLL。
2. 首个通过闸门的入口取得原子启动标志，固定当前 DLL，将模块句柄、来源、功能清单和服务注册函数传给 `Runtime::Initialize`。同步启动失败可重试。另一入口和诊断初始化同步重入的 TAP 工厂都无需等待。运行时还会检查活动会话和按 PID 命名的互斥体，避免重复创建引擎。
3. 运行时在专用 STA 上异步读取配置并检查安全模式。安全模式跳过服务和功能。常规会话按顺序注册 `HookRegistry`、`SymbolResolver`、`ShellStateSource`、`XamlHost` 和借用该宿主的 `RuleEngine`。Shell 事件源启动失败时不发布失效实例。规则引擎先订阅镜像，再发起诊断连接。
4. 运行时随后按清单启动功能。全项目只在 [feature_list.cpp](../../src/apps/loader/src/feature_list.cpp) 登记功能，目前已接入 `taskbar_transparency`。

## XAML 时序

桌面已运行时，宿主已经通过 `InitializeXamlDiagnosticsEx` 请求了一次连接。加载器将这次工厂调用和引擎服务注册绑定到同一个 `ExternalConnection`，由 `XamlHost::AttachExternal` 接收会话。若 `SetSite` 先到，先取得敏捷引用，待引擎发布会话后订阅。若引擎先到，工厂只接收该会话的弱引用。配对只执行一次，撤销后的旧 TAP 无法绑定后续版本。此路径不再从 Explorer 内发起第二次诊断连接。

诊断服务在 `AdviseVisualTreeChange` 内同步枚举已存在的可视树。桌面已运行时，回调先复制元素信息，暂存这轮变更。订阅成功返回后才在引擎 STA 按序应用，属性写入通过元素所属的 UI 队列执行。首批变更和后续增量的投递共用一把锁，失败或会话关闭时丢弃未回放的变更。验证时分别检查 `AdviseEnd` 和 `BackgroundWrite`，不能只看宿主启动或功能状态。

Shell 服务对象路径仍由 `XamlHost::AttachWhenReady` 先订阅、再立即尝试 `Attach`，避免在检查和订阅之间漏掉加载事件。主动挂入前先发布会话，供诊断接口回调的工厂使用。

SSO 早期只借用已加载的 `Windows.UI.Xaml.dll`，不强制加载，不等待 UI 线程。首次尝试未就绪时，以下任一事件都能触发重试。

- 符号解析器与 XAML 共用 `runtime::DllLoadNotification` 对 `LdrRegisterDllNotification` 的封装。加载通知只匹配模块名并提交预建工作项，工作项将重试投递到引擎 STA。
- `ShellStateSource` 发现本进程的主副任务栏或其 XAML 宿主子窗口创建、显示时，按帧合并并报告 `taskbarCreated`。即使显示器状态没有变化，也能触发重试。

连接发起成功或 `Detach` 时撤销等待，已投递的重试只持弱引用。可视树订阅和首次回放异步完成。首帧效果留待 B11 在 Win11 实机验证。

## 备选加载时机

在 `HKCU\Software\GlassPill\General` 将 DWORD 值 `EarlyAttachMode` 设置为 `1`（`XamlHostHook`），下次 Explorer 通过 SSO 启动时生效。删除该值或设为 `0` 即恢复默认。运行时通过 `StartupContext` 提供本次会话的加载来源和已迁移的配置。安全模式不装配服务，外部注入仍直接走普通路径。

1. 装配方给 `XamlHost::AttachWhenReady` 传入 `HookRegistry`。宿主先订阅 DLL 和任务栏事件，随后检查 XAML 是否已加载。加载器锁内只匹配模块名、唤醒预建工作项。引擎 STA 取得模块引用，预建诊断请求，按[候选规则](../../src/engine/xaml/rules/early_attach.h)尝试替换 Windows.UI.Xaml.dll 导入的 `RoGetActivationFactory`。
2. 原调用成功且完整类名为 `Windows.UI.Xaml.Hosting.DesktopWindowXamlSource` 时，首个命中线程在交还工厂前同步调用 `XamlHost::Attach`。重入及后续调用透传。回调唤醒引擎 STA 撤销临时组，避免在守卫内等待自身退出。模块引用覆盖挂钩期，关闭也会撤钩并取消等待。
3. SSO 路径中的两种进程内挂入方式都在收到 Add 时立即更新镜像并匹配已登记的规则，释放锁后在同一次 UI 回调内保存原值、写入属性。其他 UI 线程的节点仍由各自的调度器处理。普通树订阅者仍在引擎 STA 上运行，设置更新和撤销沿用原有队列。采集工具的被动 AttachExternal 仍将树变更投递到引擎 STA。

**风险与回退**　不同 Build 可能使用别的导入、缓存工厂或从其他模块发起激活。找不到导入、安装失败、装钩后 2 秒未命中或同步挂入失败时，查看 `[xaml]` 的 `early attach unavailable` 日志。宿主撤销临时钩子，立即尝试普通挂入，未就绪时保留后续重试。卸载失败时回调只透传，记录 `early hook removal failed`。

同步挂入表示诊断连接已发起。为避免 UI 线程死锁，`SetSite` 仍由后台线程执行可视树订阅，激活线程不等待回放。通知调度、订阅和功能注册都可能晚于首帧，同步属性写入也会增加 UI 回调耗时。B11-S4 需在 Win11 上验证各 Build 的实际调用模块、首次 Add 和首帧的先后顺序及闪烁情况。

## 同版本卸载后重装

Windows 可能为同一路径返回已固定在 Explorer 中的 DLL，即使磁盘上的旧文件已经改名。加载器将模块驻留和引擎运行分开判断。首次启动和重装共用原子启动保护。只有独立卸载成功、引擎线程结束、实例互斥体已释放且原安装路径重新存在时，来自宿主的新 TAP 请求才可以重新启动。启动中、清理中、清理失败、升级交接及 Shell 关闭均不允许重装入口抢占。

重装重新创建诊断连接、运行时和服务，不复用已关闭的会话。若 Windows 复用了映像，启动日志使用新的 `run` 和 `Reinstall` 起点，不重复记录 `DllMain`。检查同一轮的 `AdviseEnd` 与 `BackgroundWrite`，避免用第一次安装的记录误判重装成功。

## 在同一桌面升级

首次订阅时，`TreeRelay` 接受系统回调并向当前 TAP 转发。它保存元素句柄、层级、名称、类型、所属 UI 队列和 WinRT 弱引用。诊断端重新连接后，原句柄可能已无法解析。回放时只在原 UI 线程解析弱引用，通过 `IElementSink` 将仍存活的对象借给新引擎，新引擎重新采集属性和调度上下文。中转对象不保留 XAML 元素强引用。升级停用旧功能时，`UnloadForUpgrade` 断开旧 TAP，把中转对象暂存在本进程的 `CoreApplication::Properties` 中，旧引擎和监听线程退出。交接期间的增删仍更新树结构。

新引擎通过私有 COM 接口 `ITreeRelay` 接管同一订阅，跨版本只传 COM 接口。它移除交接项并取消 30 秒定时器，在每个原 UI 队列上按父子顺序回放快照，再转发该队列的增量。过期回调按代次丢弃。日志 `visual tree subscription` 中 `reused=true` 表示接管，`AdviseEnd` 此时表示接管返回，实际写入需另查 `BackgroundWrite`。旧映像仍可执行中转代码，功能规则和背景写入由新引擎负责。

没有接管时，定时器撤销系统订阅并移除交接项。独立卸载不经过交接，当前引擎直接要求中转对象撤销系统订阅。若以后修改跨版本接口，需同步更换接口 IID 和属性键。

## 关闭与 DLL 驻留

- `SSOCMDID_CLOSE` 调用 `Runtime::Shutdown(Normal)`。正常退出时，确认的 `WM_ENDSESSION` 或本进程 Shell 桌面窗口销毁且没有替代窗口也请求正常关闭。仅重建任务栏不会关闭引擎。引擎线程上的请求排队执行，避免在回调内析构服务。
- 宿主发送 `UnloadEngine` 时，运行时已在 STA 上，直接进入与 `Shutdown(Unload)` 共用的 `Finish`，随最终状态确认命令序号。停止订阅后逆序停用功能，随后逆序释放规则引擎、XAML 宿主、Shell 事件源、符号解析器和钩子注册表。XAML 宿主通知订阅线程退出，并将该线程完成 `UnadviseVisualTreeChange` 和释放诊断引用的结果纳入 `UnloadScope`。STA 不阻塞等待。清理成功才发布 `NotLoaded`，撤销失败或超过运行时的 1500 毫秒期限则发布 `Faulted`。
- `NotLoaded` 表示功能和服务已撤销。诊断端仍可能持有 TAP 接口，升级交接期间还会保留可视树中转对象。主动 `FreeLibrary` 会使残留回调或虚表指向失效代码，可能导致 Explorer 崩溃。因此通过闸门的加载器在启动前用 `GET_MODULE_HANDLE_EX_FLAG_PIN` 固定自身，`DllCanUnloadNow` 持续返回 `S_FALSE`。Shell 关闭后不再接受启动。独立卸载后，同版本重装可以通过新的外部 TAP 请求启动新会话。

强制终止进程时无法保证收到关闭通知。禁止在 `DLL_PROCESS_DETACH` 中等待或补做 COM 清理。
