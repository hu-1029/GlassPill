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
