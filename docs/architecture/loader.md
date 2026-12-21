# GlassLoader 的启动与关闭

同一份 `GlassLoader.dll` 提供 Shell 服务对象和 XAML 诊断插件（TAP）两个 COM 类。两条路径遵循 [ADR-0003](../adr/ADR-0003-早期加载机制.md)。`DllMain` 保存模块句柄并关闭线程通知。B11-S4 经用户批准，在进程附加入口额外读取一次 QPC 到静态存储。日志、启动、挂入和关闭都在加载器锁之外进行。见[首帧测量口径](../research/early-load-timing.md)。

## 两条入口

| 场景 | 触发点 | 运行时记录的来源 |
| --- | --- | --- |
| Explorer 启动时加载 Shell 服务对象 | `CLSID_GlassLoaderShellService` 的 `IOleCommandTarget::Exec(SSOCMDID_OPEN)` 调用 `StartFromShellService()` | `ShellServiceObject` |
| 桌面已运行，宿主通过 XAML 诊断接口请求加载 | `DllGetClassObject(CLSID_GlassXamlTap)` 成功取得工厂后调用 `StartFromInjection()` | `Injected` |

1. 两条路径都检查进程名、Shell 窗口或主任务栏归属以及最低系统 Build。仅在 SSO 早期两个窗口都不存在时，允许无额外命令行参数的 explorer.exe 通过。拒绝时 OPEN 仍返回 `S_OK`，TAP 工厂仍可交付，既不启动运行时也不固定 DLL。
2. 首个通过闸门的入口取得原子启动标志，固定当前 DLL，将模块句柄、来源、功能清单和服务注册函数传给 `Runtime::Initialize`。同步启动失败可重试。另一入口和诊断初始化同步重入的 TAP 工厂都无需等待。运行时还会检查活动会话和按 PID 命名的互斥体，避免重复创建引擎。
3. 运行时在专用 STA 上异步读取配置并检查安全模式。安全模式跳过服务和功能。常规会话按顺序注册 `HookRegistry`、`SymbolResolver`、`ShellStateSource`、`XamlHost` 和借用该宿主的 `RuleEngine`。Shell 事件源启动失败时不发布失效实例。规则引擎先订阅镜像，再发起诊断连接。
4. 运行时随后按清单启动功能。全项目只在 [feature_list.cpp](../../src/apps/loader/src/feature_list.cpp) 登记功能，目前已接入 `taskbar_transparency`。

## XAML 时序

默认情况下，两条路径都由 `XamlHost::AttachWhenReady` 先订阅、再立即尝试 `Attach`，避免在检查和订阅之间漏掉加载事件。注入时 XAML 通常已就绪。外部 TAP 可能先于异步服务注册到达，没有会话的 TAP 空转。宿主主动挂入前先发布会话，供诊断接口回调的工厂使用。

SSO 早期只借用已加载的 `Windows.UI.Xaml.dll`，不强制加载，不等待 UI 线程。首次尝试未就绪时，以下任一事件都能触发重试。

- 符号解析器与 XAML 共用 `runtime::DllLoadNotification` 对 `LdrRegisterDllNotification` 的封装。加载通知只匹配模块名并提交预建工作项，工作项将重试投递到引擎 STA。
- `ShellStateSource` 发现本进程的主副任务栏或其 XAML 宿主子窗口创建、显示时，按帧合并并报告 `taskbarCreated`。即使显示器状态没有变化，也能触发重试。

连接发起成功或 `Detach` 时撤销等待，已投递的重试只持弱引用。可视树订阅和首次回放异步完成。首帧效果留待 B11 在 Win11 实机验证。

## 备选加载时机

在 `HKCU\Software\GlassPill\General` 将 DWORD 值 `EarlyAttachMode` 设置为 `1`（`XamlHostHook`），下次 Explorer 通过 SSO 启动时生效。删除该值或设为 `0` 即恢复默认。运行时通过 `StartupContext` 提供本次会话的加载来源和已迁移的配置。安全模式不装配服务，外部注入仍直接走普通路径。

1. 装配方给 `XamlHost::AttachWhenReady` 传入 `HookRegistry`。宿主先订阅 DLL 和任务栏事件，随后检查 XAML 是否已加载。加载器锁内只匹配模块名、唤醒预建工作项。引擎 STA 取得模块引用，预建诊断请求，按[候选规则](../../src/engine/xaml/rules/early_attach.h)尝试替换 Windows.UI.Xaml.dll 导入的 `RoGetActivationFactory`。
2. 原调用成功且完整类名为 `Windows.UI.Xaml.Hosting.DesktopWindowXamlSource` 时，首个命中线程在交还工厂前同步调用 `XamlHost::Attach`。重入及后续调用透传。回调唤醒引擎 STA 撤销临时组，避免在守卫内等待自身退出。模块引用覆盖挂钩期，关闭也会撤钩并取消等待。
3. 两种进程内挂入方式（含宿主兜底后的普通 Attach）都在收到 Add 时立即更新镜像并匹配已登记的规则，释放锁后在同一次 UI 回调内保存原值、写入属性。其他 UI 线程的节点仍由各自的调度器处理。普通树订阅者仍在引擎 STA 上运行，设置更新和撤销沿用原有队列。采集工具的被动 AttachExternal 仍将树变更投递到引擎 STA。

**风险与回退**　不同 Build 可能使用别的导入、缓存工厂或从其他模块发起激活。找不到导入、安装失败、装钩后 2 秒未命中或同步挂入失败时，查看 `[xaml]` 的 `early attach unavailable` 日志。宿主撤销临时钩子，立即尝试普通挂入，未就绪时保留后续重试。卸载失败时回调只透传，记录 `early hook removal failed`。

同步挂入表示诊断连接已发起。为避免 UI 线程死锁，`SetSite` 仍由后台线程执行可视树订阅，激活线程不等待回放。通知调度、订阅和功能注册都可能晚于首帧，同步属性写入也会增加 UI 回调耗时。B11-S4 需在 Win11 上验证各 Build 的实际调用模块、首次 Add 和首帧的先后顺序及闪烁情况。

## 关闭与 DLL 驻留

- `SSOCMDID_CLOSE` 调用 `Runtime::Shutdown(Normal)`。正常退出时，确认的 `WM_ENDSESSION` 或本进程 Shell 桌面窗口销毁且没有替代窗口也请求正常关闭。仅重建任务栏不会关闭引擎。引擎线程上的请求排队执行，避免在回调内析构服务。
- 宿主发送 `UnloadEngine` 时，运行时已在 STA 上，直接进入与 `Shutdown(Unload)` 共用的 `Finish`，随最终状态确认命令序号。停止订阅后逆序停用功能，随后逆序释放规则引擎、XAML 宿主、Shell 事件源、符号解析器和钩子注册表，解除崩溃计数保护并发布 `NotLoaded`。
- `NotLoaded` 表示功能和服务已撤销。诊断端仍可能持有 TAP 接口，后台撤订也可能尚未返回。主动 `FreeLibrary` 会使残留回调或虚表指向失效代码，可能导致 Explorer 崩溃。因此通过闸门的加载器在启动前用 `GET_MODULE_HANDLE_EX_FLAG_PIN` 固定自身，`DllCanUnloadNow` 持续返回 `S_FALSE`。关闭后两条入口均保持空转，直到 Explorer 进程重启。

强制终止进程时无法保证收到关闭通知。禁止在 `DLL_PROCESS_DETACH` 中等待或补做 COM 清理。
