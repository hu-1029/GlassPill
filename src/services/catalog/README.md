# B00-S9 · 应用与桌面项目目录

R6 必需步骤，原生验收待复验。前置 B00-S2 的 [67d200f 与 Build #238](https://github.com/hu-1029/GlassPill/actions/runs/52460483762) 已核对。基线 4599dff 包含 d1519db。新增 [目录契约](../../contracts/ipc/include/gp/contracts/ipc/catalog.h) 和 [目录服务](include/gp/services/catalog/catalog.h)。updater 的 VerifyCatalog 校验签名，与本目录无关。

## 调用与持有关系

```mermaid
flowchart LR
  H["宿主组装（尚未接入产品）"] --> C["services/catalog"]
  H --> R["contracts/ipc · CatalogSnapshot / CatalogOpen"]
  H --> P["contracts/settings · ProfileTarget / CapabilityProbe"]
  C --> R
  C --> P
  C --> B["base/core、base/os"]
  C --> W["Windows Shell · 枚举、通知、图标、默认打开"]
  H -. 分发只读值 .-> U["搜索、程序坞、启动器、快捷组件等未来调用方"]
```

B00-S1 已登记 services/catalog。未调整规则、模块图、已发布字段、对象名或旧 IPC 版本。无服务互引。启用前及销毁后的产品调用图均为原三入口，不组装目录。移除服务和测试的 CMake 登记、服务目录、新契约和对应测试即可回退，无配置或桌面项目需要还原。

| 入口 | 输入与结果 | 所有权及边界 |
|---|---|---|
| StartShell | 宿主 STA 线程提供已有消息窗口、连续两个 WM_APP 消息号、选项与当前探测记录。检查真实 OS、修订号和架构 | 同一用户宿主创建一次，宿主持有唯一实例。窗口和回调接收者寿命覆盖实例。没有产品默认启用路径 |
| Start / LookupProbe | 受信任适配器、非零且每次启用都不同的会话号、当前配置修订号、目标和能力记录 | 复用 B00-S2 的 AssessProfile。仅在内存保存本次目标匹配的记录。键含模块、构建及修订、架构、视图、适配器版本、显示器和单项能力。应用、桌面、图标、打开依次为位 1、2、4、8。探测失败或缺证返回 ERROR_RETRY，明确不支持返回 ERROR_NOT_SUPPORTED，已验证需要非零证据。目标、配置或能力变化时销毁并重建，禁止从导入包授予权限 |
| Read / Refresh | 两种 CatalogKind 独立读取。初始或刷新中返回 E_PENDING，成功后共享不可变快照，失败返回原错误 | 路径和 PIDL 仅在服务内部。CatalogRef 用会话、目录、代次及目标号间接引用路径。按来源与身份去重，保留重名。文件身份使用卷号和文件索引，硬链接或无索引时补路径。目标号不作跨登录固定项 |
| ShellChanged | 宿主将两个消息原样转发，分别使应用或桌面代次失效。手动 Refresh 可重试失败 | 各启用根目录只注册一次。应用监视 AppsFolder 和两处 Programs，桌面监视个人及公共目录。锁定通知后立即解锁，不持有外部内存。75 毫秒合并重复变更，重扫期间再次变化丢弃旧结果。changed 仅用于发信号，接收者重新读当前状态 |
| Request | 当前引用和 1 至 512 物理像素。共享异步票据返回只读 BGRA 图像和实际宽高。失败不缓存 | 首屏只枚举元数据。单独线程按需读取图标，同键只解码一次。最多 1024 个未完成键，超限 ERROR_BUSY。LRU 以像素数组 capacity 字节计，默认 32 MiB。单图超过预算返回 ERROR_FILE_TOO_LARGE。外部仍持有的图像、在途解码和索引另计。消费时仍须比对代次 |
| Dispatch | 宿主先鉴别用户和请求来源，只有实际用户操作才传 UserAction。预览、导入或其他来源返回 E_ACCESSDENIED | v1 定长 56 字节，包含长度、版本、会话内递增请求号、配置修订号和引用。调用前已复制完整头。拒绝错误版本、长度、会话、旧代次、重放及不可用项。尝试打开即消耗请求号。文件再核身份及快捷方式目标。仅向系统提交目录枚举所得 PIDL，不传外来命令、参数或提权动词，不强制抢焦点。成功只表示 Shell 接受请求 |

Win32 错误按 HRESULT 返回。版本不符为 ERROR_REVISION_MISMATCH，过期为 ERROR_TRANSACTIONAL_CONFLICT，非法输入为 E_INVALIDARG 或 ERROR_INVALID_DATA。快照和图像是内存值，禁止将容器布局或指针当作线协议。当前未开新管道。调用方不可在 UI 线程等图标。注销前先停止分发，销毁实例时解除通知、取消队列、等待在途工作退出并释放私有表。单次同步 Shell 调用的退出时延仍需实机核对。

原生实现参考 [Shell 通知注册](https://learn.microsoft.com/en-us/windows/win32/api/shlobj_core/nf-shlobj_core-shchangenotifyregister)、[图标获取](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nf-shobjidl_core-ishellitemimagefactory-getimage)和 [Shell 打开参数](https://learn.microsoft.com/en-us/windows/win32/api/shellapi/ns-shellapi-shellexecuteinfoa)。不写快捷方式图标，不更改系统桌面或前台策略。

## 验证记录

2026-12-29，执行及日志复核为 Codex。代码 [1a8c282](https://github.com/hu-1029/GlassPill/commit/1a8c2824afcfc8cc650ecce9aa60ef9d70e0148c)，[Build #251](https://github.com/hu-1029/GlassPill/actions/runs/52491495753)，产物 1.0.0.251。初稿 877ee75 对应的 #250 被后续推送取消，未计入证据。

| 环境 | 结果和日志 | 完整构建归档 SHA-256 |
|---|---|---|
| Windows 10 19042 本地 | 仅静态检查。clang-format 18.1.8、依赖检查与 20 项检查器自测通过 | 无本地编译 |
| Windows Server 2025 [lint](https://github.com/hu-1029/GlassPill/actions/runs/52491495753/job/162390727859) | 333 个源码、39 个 CMake 文件零违规，格式、看板校验通过 | 无 |
| [x64 Debug](https://github.com/hu-1029/GlassPill/actions/runs/52491495753/job/162390728365) | 501/501，另 9 项重复验证通过。本步为 #112、#279–290 | `4e340e68f3ecb05d832c7e666910f0b3417128d27b232558bb4c43c1509a19d4` |
| [x64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52491495753/job/162390728437) | 500/500，另 9 项重复验证通过。本步为 #111、#278–289 | `bcf5c4e15ea66283e51f8412ea891f9a1b15ac14a5c68aef6e1c143609e1d592` |
| [ARM64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52491495753/job/162390728398) | 交叉编译、版本及封包通过，未在硬件运行 | `7d963ee8444917074729f194a4feb3808f8ce82a9c3e83f92302583143db49b1` |

两份 x64 日志按 CatalogProtocol、CatalogTest 检索均为 Passed。以下实测用[合成目录及故障适配器](../../../tests/unit/services/catalog/catalog_test.cpp)和[控制消息测试](../../../tests/unit/contracts/ipc/catalog_test.cpp)，不代表真实桌面、设备或下游联调通过。

| 输入与预期 | 实测及恢复 |
|---|---|
| 1000 个同名项目含打包项、失效路径与离线卷，再重复一项。初读不解码图标 | 去重后 1000 项，重名目标不同，失效和断盘分别返回 FILE_NOT_FOUND、NOT_READY。解码为 0。30 次连续变更合为一次应用重扫，两个目录合计扫描 3 次，只有一份适配器订阅 |
| 三个调用者在解码阻塞时请求同键，随后再读及换尺寸 | 三张票据及命中结果引用同一图像，32 像素解码 1 次，再读 48 像素累计 2 次。0 与 513 均拒绝 |
| 默认预算检查与缩小至 5120 字节的边界 | 初值 33554432。32、16 像素两张刚好填满。命中后插入另一张 16，最久未用项淘汰并能再加载。48 像素单图超限被拒绝，账面仍为 5120 |
| 阻塞解码，清空目录，再加回原项目才放行 | 重建项目取得新编号，旧请求返回冲突，缓存为 0。新引用可重新加载。另在解码中注销，排队和在途票据均为 ERROR_CANCELLED，订阅数归零 |
| 桌面重名、改名、虚拟项、断盘四个独立用例 | 个人与公共项目同名不合并。改名保留身份，旧引用拒绝，应用快照不变。虚拟项通过同一接口。断盘无启动，恢复后重扫可打开 |
| 预览、导入、未定义来源、错误会话和错误长度 | 启动计数 0。用户打开注入 E_FAIL，重放同号拒绝，换新号恢复，合计调用 2 次。版本、配置修订号、目录类别和请求号另做反例 |
| 变更构建和修订、撤回图标或启动能力 | 旧证据不命中。探测失败返回 ERROR_RETRY，不支持返回 ERROR_NOT_SUPPORTED，已验证记录可读。无有效目录能力时未订阅 |
| FailedRefreshAndDecodeRecoverWithoutPrivatePaths 故障回放 | 图标 E_FAIL 两次后重试成功。枚举 E_FAIL 后缓存为 0，路径形显示名返回 ERROR_INVALID_DATA，恢复合法名称后重新加载成功，销毁后订阅为 0 |

## 界面与原生复验

基线与实施提交的 src/apps、src/ui、src/features、src/engine、resources 树相同。页面注册文件均为 1081586，可见清单为通用、任务栏、诊断、关于。目录动作在导航、搜索、托盘、快捷键、旧路由、读屏和主题预览均无新入口。未编写专用控件或绑定。四态可见性、截图、双语、键盘、读屏和真实读回留在动作联调阶段。无持续绘制、动画或暂停路径，掉帧、帧 P95 与暂停观察不适用。

本机未发现可用的隔离 Win11 管理工具，仓库自托管运行器为 0。下述项目均未实测，必需步骤保持待办。

1. 仅在隔离的 Win11 客户端（构建至少 22621，含打包应用）使用上述完整归档。核对摘要后，在解压目录的 PowerShell 会话执行下列只读冒烟。integration 标签默认不参与单测。测试仅在本进程注入读取探测记录，创建测试消息窗口，检查两份真实快照、打包应用两种图标、预览与导入拒绝以及宿主窗口仍有效。没有真实启动权限。

   ```powershell
   $env:GP_CATALOG_ISOLATED_WIN11 = '1'
   try { .\gp_test_services_catalog_native.exe --gtest_filter=CatalogNative.IsolatedReadOnlySmoke }
   finally { Remove-Item Env:GP_CATALOG_ISOLATED_WIN11 }
   ```

2. 在隔离宿主转发 ShellChanged，记录真实安装、卸载、个人与公共同名、改名、虚拟项、断盘重接和删除中解码的前后代次及错误码。复核目录通知没有重复订阅，真实快捷方式、打包应用和普通项目只在明确用户操作后打开，撤回能力后拒绝。补齐千条真实目录、三方共用图标和异常恢复对照。
3. 记录系统构建及修订、架构、设备、候选摘要、日志和复核人。对照未启用、启用、关闭和注销，核对无残留窗口、轮询或私有路径导出，保留同设备前后截图。按 R6 性能预算复测真实缓存与私有字节、句柄、静置和多轮开关。涉及个人内容的原始证据只留受控设备。
