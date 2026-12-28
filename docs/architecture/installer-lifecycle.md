# GlassPill 安装、升级与卸载

MSI 以计算机为单位安装在 `ProgramFiles64Folder\GlassPill`。x64 和 ARM64 各有独立的 UpgradeCode。登录任务和用户数据按运行维护操作的账户处理，不遍历其他用户配置文件。

## 首次安装

1. Windows Installer 检查系统版本、原生架构和已安装产品。手动部署且未受 MSI 管理的旧注册会触发提示，安装器不接管这些文件。
2. MSI 在事务内安装宿主、设置程序和加载器源文件 `GlassLoader.<版本>.bin`，由 `DuplicateFiles` 在同目录生成 `GlassLoader.<版本>.dll`。宿主和 HKLM 的 CLSID 始终指向 DLL。MSI 同时写入 ShellServiceObjects，创建快捷方式。标准动作失败时由 MSI 回滚。
3. `InstallFinalize` 成功后，`/postinstall` 在普通权限的交互会话中启用登录任务并启动宿主。服务会话和已提权进程跳过常驻启动。首次安装和升级都检查主功能的目标状态 `&Main = 3`。交互安装不选桌面快捷方式会传入 `REMOVE=DesktopShortcut`，此时仍须运行主功能的安装动作。

## 同一版本重装

独立卸载后再次使用同一个 MSI，活动 DLL 在磁盘上重建，Explorer 仍可能按原路径返回已停止的映像。新宿主发起连接后，加载器检查[上次会话的退出结果](loader.md#同版本卸载后重装)，满足条件时重新启动引擎。测试时保留原进程和映射，既核对安装状态，也核对新会话的启动和背景写入记录。

## 覆盖升级

1. MSI 查找同架构旧产品，检查版本和第四段构建号。交互和静默升级都不询问或重启资源管理器。安装前读取已注册的旧加载器文件名，兼容 193 及更早的固定名。
2. 在 `InstallValidate` 前，新包内嵌的宿主执行 `/prepare-upgrade`。它核对进程路径，依次请求设置程序和常驻宿主退出，分别最多等待 5 秒，避免常驻宿主最后一次写入覆盖维护命令。
3. 即使托盘已经退出，仍通过当前会话的 IPC 依次发送 `StopAllFeatures` 和 `UnloadForUpgrade`（命令值 7），分别等待回执。前者撤销任务栏效果，后者关闭钩子、停用旧引擎并交出可视树订阅。旧引擎对未知命令返回 `E_INVALIDARG` 时，改发 `UnloadEngine`。首次请求超时仍尝试卸载，以最终的 `NotLoaded` 回执为准。引擎不存在可继续。进程或引擎无法确认停止时终止升级，不强杀进程。
4. `InstallInitialize` 后，`RemoveExistingProducts` 自动卸载旧产品。嵌套卸载带有 `UPGRADINGPRODUCTCODE`，跳过独立卸载的清理步骤，保留登录任务、设置、缓存和日志。
5. 对仍存在且需要替换的 DLL，在 `RemoveDuplicateFiles` 前先登记 `RestoreLoader`，再由提权的 `StageLoader` 改名为同目录的 `GlassLoader.pending.{GUID}.dll`。每次事务使用独立 GUID。提权动作验证目标目录，仅从系统的 64 位程序目录推导路径，拒绝重解析点。旧文件名只接受固定名或四段数字版本名。
6. `InstallFiles` 放入新版文件。MSI 更新注册和快捷方式，提交时由 `RetireLoader` 处理旧映像。成功后以 `/postupgrade` 启动新宿主，保留原有自启选择。
7. 旧映像已固定在 Explorer 里。磁盘改名不会改变加载器记录的模块路径。新宿主使用自身版本对应的独立 DLL，设置页和诊断包按同一规则核对 COM 注册。无版本号的文件名仅供内部测试和旧版本迁移使用。交接有效时，新引擎接管原订阅并从各 UI 队列获取当前树，避免让系统再次遍历桌面所有 XAML 根节点。首次接入、旧版不支持交接或已超时的情况仍需向系统订阅。验收须核对 Explorer 的 PID 和启动时间、引擎版本、透明功能状态及实际背景写入日志。

## 回滚

准备阶段仅请求运行中的程序退出。提交前失败时，MSI 先撤回新文件，再由 `RestoreLoader` 把本事务的暂存文件改回原名，随后回滚旧产品的移除和注册表变更。恢复操作不覆盖其他文件。宿主清理跳过所有 `.pending.` 文件。已关闭的应用窗口和引擎不会自动重启。30 秒内没有新引擎接管时，进程内计时器移除交接项并撤销订阅。卸载回滚不删除登录任务和用户数据。

## 交互界面的占用检查

Windows Installer 在 `InstallValidate` 阶段就会检查占用，此时事务中的 `StageLoader` 还不能运行。`MSIRESTARTMANAGERCONTROL=DisableShutdown` 禁止系统自动关闭桌面，但仍会检查文件。Windows 的基础界面卸载可能禁用嵌入式 UI，194 的卸载在这一步曾要求关闭 Explorer。因此 File 表只列出不会被映射的加载器源文件。运行副本由 DuplicateFile 表管理，卸载时先暂存运行副本，再移除副本和源文件。这个顺序不依赖界面回调。

为兼容旧包的覆盖升级，嵌入式 UI 在准备维护后收到 `FilesInUse` 时仍用 Restart Manager 分别查询两个程序和加载器。只有两个程序均已释放且 DLL 仍被占用时才继续。查询失败或程序仍被占用时保留原生提示。此处不关闭任何进程。

升级期间有两次检查。新包第一次通过后，`RemoveExistingProducts` 还会在旧包内再次运行 `InstallValidate`。因此占用处理跨越外层 `InstallInitialize`，直到外层 `StageLoader` 才结束。

## 独立卸载

1. 完整交互界面提供「彻底删除个人设置与日志」，默认关闭。静默卸载可执行 `msiexec /x GlassPill-<版本>-x64.msi /qn PURGE_USER_DATA=1`。省略该属性即保留设置和日志。
2. MSI 用嵌入副本执行 `/prepare-uninstall /defer-cleanup`，停止功能后发送 `UnloadEngine`，直接撤销系统订阅，不保留交接对象。卸载时引擎无响应不会阻止清理。单独执行 `GlassPill.exe /prepare-uninstall` 还会立即关闭自启，MSI 将此步骤延至提交成功。
3. MSI 移除 HKLM 注册和快捷方式，暂存当前 DLL（包括同版本），移除应用文件。若额外的文件句柄禁止重命名，记录错误并交给标准 `RemoveFiles` 处理。
4. 提交时清理暂存 DLL 和空安装目录。提交后嵌入副本执行 `/finish-uninstall`，关闭当前用户登录任务，删除 `%LOCALAPPDATA%\GlassPill` 下的 `cache` 和 `symbols`。只有选择清除时才附加 `/purge-user-data`，同时删除 `HKCU\Software\GlassPill` 与 `logs`。不跟随目录链接，不删除未列入清理范围的其他文件。提交后的清理失败不触发产品回滚。

## 旧 DLL 何时消失

[加载器的驻留约定](loader.md)允许已停用的映像继续留在 Explorer 内存中，直到该进程退出。提交时先尝试直接删除备份。仍被映射时改名为 `GlassLoader.old.<FILETIME>.dll`，用 `MoveFileExW` 和 `MOVEFILE_DELAY_UNTIL_REBOOT` 登记下次系统启动删除。只登记唯一的退役文件名，避免误删重装后的正式文件。卸载时若目录尚未清空，另行登记空目录删除。

为便于提前清理，仅给交互用户授予该退役文件的删除权限，跳过硬链接和重解析点。宿主下次启动和 MSI 提交时会重试清理已释放的时间戳备份，兼容旧版 GUID 备份。清理失败时仍可等待系统启动处理。升级和卸载不要求用户立即重启电脑。

## 验证范围

注册服务测试在临时目录实际加载 DLL，改名并放入不同的新文件，通过导出函数区分同进程中实际加载的两个模块，再验证释放前后的清理行为。隔离的用户数据测试覆盖只读 PDB、设置与日志保留、主动清除和无关文件保护。宿主测试核对两条 IPC 命令各自的回执。

云端 x64 构建机执行双语安装与卸载，用隐藏窗口模拟旧应用，在单独进程中保持测试 DLL 映射。故意让升级在提交前失败以核对旧产品与文件的恢复，随后检查正常升级、独立卸载、文件哈希和延迟删除记录。测试不重启真实桌面。
