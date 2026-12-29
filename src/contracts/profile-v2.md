# B00-S2 · ProfileV2 主题清单与能力契约

每条记录描述一个模块的一份全局或逐屏配置。沿用 [R6 模块边界](../../docs/architecture/module-boundary.md)，保留注册表 SchemaVersion 1、SharedStateV1 和现有对象名。清单 schema 2、控制消息版本 1 与这两项旧版本彼此独立。此处只约定输入、输出与失败行为。

```mermaid
flowchart LR
    Caller["调用者（持有当前会话、基线和探测记录）"] --> IPC["contracts/ipc · 校验消息与回执"]
    Caller --> Settings["contracts/settings · 读取、预览、提交前检查"]
    IPC --> Core["base/core"]
    Settings --> Config["base/config · 只读旧键"]
    Config --> Core
```

两份契约不互引。调用方先验证用户身份和消息头，再解码清单。预览与提交时，消息基线和清单修订号均须匹配同一当前版本。预览不持久化，提交前重新检查。调用者持有输入缓冲区与探测记录，读取期间保持不变。返回的快照和字节串独立拥有数据。失败返回 HRESULT 或失败的 `gp::Result`，不交付部分对象。

## 清单读写

[profile_v2.h](settings/include/gp/contracts/settings/profile_v2.h) 的 `SerializeProfile` 和 `DeserializeProfile` 仅转换字节。上限 65,536 字节，整数均为无符号小端。下表为本步选择的内部协议，字节偏移从 0 开始。

| 偏移 | 字节数 | 定义 |
|---|---:|---|
| 0、4 | 各 4 | schema 固定为 2，总长度含头 |
| 8 | 8 | revision，提交所依据的修订号 |
| 16、20 | 各 4 | module 稳定编号、资源数。模块 0 保留给旧快照 |
| 24 | 8 | display 稳定屏幕键，0 表示全局 |
| 32、40 | 各 8 | capabilities 的必需位和可选位。每模块独立编号，两组不能重叠 |
| 48 起 | 每项 32 | 按序传递资源内容摘要，不传路径和句柄 |
| 资源后 | 每项 8 加值长度 | 字段编号、值长度各 4 字节，后接原始字节。编号为严格递增的正整数，允许空值 |

可选字段只作数据保存，未知内容不执行、不授予能力。资源校验与外来包归 B19-S1。序列化样本见 [独立 59 字节清单](../../tests/unit/contracts/settings/profile_test.cpp)及[40 字节消息头](../../tests/unit/contracts/ipc/profile_protocol_test.cpp)，两组样本各自指定修订号。不能直接传输包含容器的 C++ 对象。

### 旧配置只读投影

v1.0.0 与精简版的 `schema.h` 均为 Git 对象 `44ca9ab`。调用方传入只读 `IConfigBackend` 与按编号升序的键描述符。只读显式选中的字段，未选择的键留在原处。已选择但未知语义的值按字段编号保留。编号由提供描述符的调用方稳定维护，禁止复用。

- `ReadLegacyProfile` 只接收 DWORD 版本 1，缺失 Revision 按 0 处理。缺失可选键跳过，不补默认值。原始读取错误向上返回。
- 每个旧值先写入 4 字节的值类型，再放 DWORD 或不含终止符的 UTF-16LE。采用配置后端返回的逻辑类型。布尔和有符号整数按注册表 DWORD 表示归一。
- 生成的模块 0 快照无能力、无资源，提交检查返回 `E_ACCESSDENIED`。旧形态、模糊和开关值不触发动作。映射归 B09-S8。快照不调用写入、删除、版本迁移或修订号递增。

## 能力、请求与回执

[profile_capabilities.h](settings/include/gp/contracts/settings/profile_capabilities.h) 定义按模块、构建及修订、架构、目标视图、适配器版本、屏幕和单个能力位索引的探测记录。探测方提供当前记录、证据编号与替代项，同一目标同一请求位不得重复。目标任一字段变化后旧记录失效。已验证必须有证据，替代项无权替代必需能力。`AssessProfile` 区分已验证、不支持、探测失败，另报未知或尚未探测的位。可选缺项通过 `missingOptional` 逐位反馈。已知能力掩码来自目标模块，不能由清单指定。

[profile_protocol.h](ipc/include/gp/contracts/ipc/profile_protocol.h) 用 40 字节请求头与 56 字节回执头，附加数据上限均为 64 KiB。请求头依次为总长度、协议版本、会话、操作（各 4 字节），请求号、基线、事务号（各 8 字节）。回执复用相同布局的头，总长按回执计算，追加 4 字节 HRESULT、4 字节保留零和 8 字节当前修订号。每个请求号在当前会话内唯一且非零。

| 操作 | 条件与结果 |
|---|---|
| Probe 1 | 无事务号，只查询能力。探测结果由探测方单独提供，不修改当前配置 |
| Preview 2 | 无事务号，附清单，返回能力差异。成功回执的修订号须与基线一致 |
| Commit 3 | 非零事务号，附清单。`CheckProfileCommit` 返回 S_OK 表示预检通过，实际写入与回执归 B00-S3 |
| Undo 4 | 引用非零原事务号，不附清单。须与当前基线匹配，允许失去能力后请求恢复。实际条件回滚归 B00-S3 |

`ReadProfileReply` 只接收仍在等待的请求，核对会话、请求号、事务号、操作、基线和长度后返回原状态。调用方负责超时与取消，过期请求从等待集合移除。拒绝回退到更早修订号的成功写入回执。

| 返回值 | 处理 |
|---|---|
| `ERROR_REVISION_MISMATCH` | 格式版本不匹配，停止，禁止覆盖 |
| `ERROR_INVALID_DATA`、`E_INVALIDARG` | 长度、字段、操作、目标或探测记录无效，拒绝 |
| `E_ACCESSDENIED` | 会话不匹配或只读旧快照 |
| `ERROR_TRANSACTIONAL_CONFLICT` | 基线冲突或回执不匹配，丢弃过期结果并重读 |
| `ERROR_NOT_SUPPORTED` | 未知或明确不支持的必需能力，拒绝提交 |
| `ERROR_RETRY` | 必需能力探测失败或没有当前证据，须重新探测 |
| `E_OUTOFMEMORY` | 构造快照或缓冲失败，原值不变 |

表中 Win32 错误均经 `HRESULT_FROM_WIN32` 返回。

## B00-S2 验收记录

2026-12-29，执行与日志复核为 Codex。前置 B00-S1 的 [实施构建 #235](https://github.com/hu-1029/GlassPill/actions/runs/52455867200) 与 [进度构建 #236](https://github.com/hu-1029/GlassPill/actions/runs/52457255545) 均成功。基准 `60457ce` 包含精简版 `d1519db`。本步验收绑定 [67d200f](https://github.com/hu-1029/GlassPill/commit/67d200f4b824f327082c20330accff3021bf8245) 和 [Build #238](https://github.com/hu-1029/GlassPill/actions/runs/52460483762)，版本 1.0.0.238。

| 环境与日志 | 实测 |
|---|---|
| Windows 10 19042，本地 | 仅静态检查。clang-format 18.1.8 通过，原八个契约头的 Git 内容逐字节一致 |
| Windows Server 2025 · [lint](https://github.com/hu-1029/GlassPill/actions/runs/52460483762/job/162288017036) | 316 个源码、35 个 CMake 文件零违规，20 项工具自测通过，看板同步 |
| [x64 Debug](https://github.com/hu-1029/GlassPill/actions/runs/52460483762/job/162288017052) | 453 项通过，含下表新增 12 项，另 9 项重复验证通过 |
| [x64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52460483762/job/162288016643) | 452 项通过，含同一组新增 12 项，另 9 项重复验证通过 |
| [ARM64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52460483762/job/162288017042) | 交叉编译、版本和封包检查通过。未在 ARM64 硬件运行 |

以下用例在两个 x64 日志中均有 Passed 记录，按 `ProfileTest.` 和 `ProfileProtocolTest.` 检索。构建 22621、修订 1 等探测数据是协议测试输入，不作设备支持声明。

| 输入与预期 | 实测与恢复 |
|---|---|
| v1.0.0 键样本 Shape=2、Desktop.Effect=4 和精简版无 Shape、Desktop.Effect=1，各读两遍 | 两组均用随机 GUID 隔离注册表，类型与值字节不变。旧开关不激活，未知字符串保留，缺失键未补写，重编码一致。提交返回 E_ACCESSDENIED，测试子树删除成功 |
| 未来主版本、错误类型、错误长度、超量资源、能力位重叠、无效字段各读两遍 | 版本拒绝或数据错误，未修改输入。全截断序列与重复字段拒绝，原合法样本重新读写与输入完全相同 |
| 独立字节样本、64 位修订号、未知可选位与扩展、资源摘要、内存后端数值、长度边界 | 逐字节往返，内存后端与注册表的 DWORD 表示一致。65,536 字节接受，多 1 字节拒绝 |
| 已验证、明确不支持、探测失败、未探测、未知能力 | 仅当前证据可放行必需位。未知必需位即使有伪称已验证的记录也拒绝。可选缺项逐位列出。逐一更换目标字段均要求重探 |
| 探测、预览、提交、撤销，错误版本、会话、大小、过期基线与迟到回执 | 头与清单之一过期即冲突。重放同一 E_FAIL 两次，恢复成功回执后配对原事务的撤销回执，迟到的提交回执拒绝。这里只验证消息，未进行持久化事务 |

**边界复核与撤销。** 初稿 `102fa0d` 的独立结果头引用使直接依赖增至 141 条。合并清单与旧值读取接口后复用配置后端的公开返回类型，未改白名单。[Build #237](https://github.com/hu-1029/GlassPill/actions/runs/52460274041) 被后续提交取代，未计入验收。基准与 #238 按扫描器提取的跨模块直接边去重后均为 140 条，集合差为空。上图仅表示未来调用顺序。当前没有产品调用方，移除新增头与对应测试即可恢复原路径，无需还原任何用户键。

**界面与性能适用范围。** 前后 `src/apps`、`src/ui`、`src/engine`、`src/features`、`src/services` 和 `resources` 树完全相同。页面注册文件均为 `1081586`，清单均为通用、任务栏、诊断、关于。导航、搜索、托盘、快捷键、路由、读屏、主题预览均未新增入口。未编写专用界面。四态可见性、双语、键盘、读屏、截图与实际设备读回留给有真实动作的联调。未添加窗口、绘制、动画、轮询或暂停路径，帧预算、掉帧、P95 和暂停观察不适用。本机未运行原生桌面测试。
