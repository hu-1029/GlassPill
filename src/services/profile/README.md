# B00-S3 · 配置事务、撤销与异常恢复

[ChangeJournal](include/gp/services/profile/change_journal.h) 协调当前用户的模块配置。[PrivateFile](../../base/config/include/gp/base/config/private_file.h) 提供独占读写和受保护的原子替换。依赖 [B00-S2](../../contracts/profile-v2.md) 的清单 schema 2 和能力契约。两份私有文件使用独立的版本 1，沿用原有注册表、消息和对象名。

## 边界和生命周期

```mermaid
flowchart LR
    Test["离线调用方 · 本步为单测"] --> J["services/profile · ChangeJournal"]
    J --> S["contracts/settings · ProfileV2 与能力预检"]
    J --> I["contracts/ipc · 冲突码"]
    J --> D["contracts/ids · 用户目录名"]
    J --> O["base/os · 已知目录"]
    J --> C["base/config · PrivateFile"]
    C --> F["独占锁 · 当前用户 DPAPI · 同目录替换"]
```

- 由用户进程按需调用 `OpenForCurrentUser`。两个文件放在当前用户 LocalAppData 下的 `GlassPill/recovery`，固定先锁 `transactions.dat` 再锁 `fields.dat`。各自的 `.lock` 句柄禁止共享。正常释放实例或进程退出即释放锁，锁文件是否存在不代表有写者。同一实例重入或竞争返回 `ERROR_BUSY`。
- 调用方持有输入，在同步调用期间保持不变。服务接管两个文件对象，返回的字段、快照与探测结果各自拥有数据。测试可注入隔离的存储。应用不把路径、事务原值、所属事务、步骤或探测证据交给导入包指定。仅模块明确选中的正整数字段可写。未选字段和资源摘要不执行，旧模块 0 仍只读。资源解析、外来包校验和旧值映射留在各自步骤。
- 文件内容为带类型和版本的 CBOR，先按用户和文件用途保护，再写临时文件、刷盘并在同目录替换。读取不认临时文件，损坏、类型错误和版本不符都停止操作。不向清单导出恢复记录。保护范围为离线配置与导入内容隔离，不能防止拥有相同用户权限的任意进程删除或重放整份文件。
- 本步只处理受此单写者管理的字段。手动恢复可在没有桌面进程的用户进程内打开实例并调用 `Recover` 或 `Rollback`。没有新增命令行、设置入口或 MSI 动作。宿主与安装链后续接入时必须先停止接单，再调用 `RestoreBeforeUninstall`，遇到存储错误保留记录并重试，不能先清理文件。

## 调用顺序

1. 重开后先 `Recover()`，再用 `Inspect()` 读取上次已提交的字段、修订号、最大已登记事务号、可撤销事务号、冲突字段和待恢复标志。事务号由协调方单调递增分配，零保留。每个模块的 revision 必须匹配同一个当前版本。按资源、布局、外观的次序提供模块及字段，最多 64 条清单、1,024 个不重复字段，每条遵守 64 KiB 契约。私有文件上限各 16 MiB，含保护开销。
2. `RecordProbes` 按模块、系统构建及修订、架构、视图、适配器版本、屏幕键和单一能力位记录三态及证据。目标改变后 `LookupProbe` 不命中。预检、开始和最终提交均向 B00-S2 提交当前证据，缓存本身不授予能力。探测失败或缺证要求重探，明确不支持或未知必需能力拒绝。
3. `Preflight` 只读。一般用 `Execute` 同步执行，失败自动尝试取消。分步调用先 `Begin`，原值来自实时读回，按模块、屏幕、字段保存有序的原值、目标值、所有权和事务号。空值与不存在分开，相等字段跳过。待处理记录持久化成功才能 `ApplyNext`。
4. 每次写入后将返回的 `Receipt{transaction, step}` 交给 `Acknowledge`，核对顺序及实际值，持久化确认进度。未确认重试只重发同一回执。收到 `ERROR_NO_MORE_ITEMS` 时以原计划和当前证据调用 `Commit`。清单、目标、已确认数量及读回都匹配才提升版本，发布快照与清理待处理记录共用一次替换。未完成时 `ReadField` 拒绝交付部分配置。分步调用失败或超时由持有方 `Cancel(id)`。
5. 崩溃后不续写。未发布按逆序检查，已是原值则跳过，只有值和所属事务同时匹配才还原。其余字段保留并记入冲突清单。已发布的事务保持生效。`WriteUserField` 写入用户值并清除归属，即使字节与目标相同也保留。撤销或卸载先持久化恢复意图，批量替换还原值后再清理日志，清理失败可重放。
6. `Rollback(id, revision)` 仅撤销最近一次发布，成功处理后修订号继续增加。跨多次提交的卸载使用最早仍有效的原值。撤销与卸载都允许能力失效。发生冲突时其他字段仍可成功还原，应重读 `Inspect`，区分已处理的冲突和仍需重试的存储失败。

| 结果 | 含义 |
|---|---|
| S_OK / S_FALSE | 成功 / 无差异、重复确认或无待恢复操作 |
| ERROR_TRANSACTIONAL_CONFLICT | 基线、事务号、步骤、提交计划或条件恢复冲突 |
| ERROR_BUSY / ERROR_IO_INCOMPLETE | 竞争或未完成恢复 / 未全部确认 |
| ERROR_RETRY / ERROR_NOT_SUPPORTED | 需重探 / 必需能力不可用 |
| E_INVALIDARG / E_ACCESSDENIED | 非法字段或重复 / 只读旧模块等拒绝访问 |
| ERROR_INVALID_DATA / ERROR_REVISION_MISMATCH | 损坏或格式版本不符 |
| ERROR_DISK_FULL 等存储错误 | 保留最后成功写入的记录，释放空间后重试恢复 |

Win32 错误通过 HRESULT_FROM_WIN32 返回。私人文件不进入常规日志，测试只记录合成值。

## 验证记录

2026-12-29，执行与日志复核为 Codex。基准 `ba2fee1` 包含精简版 `d1519db`。前置 B00-S2 的 [实施构建 #238](https://github.com/hu-1029/GlassPill/actions/runs/52460483762) 与 [进度构建 #239](https://github.com/hu-1029/GlassPill/actions/runs/52462515775) 均成功。初稿 `865819c` 的 [#240](https://github.com/hu-1029/GlassPill/actions/runs/52465455464) 三个架构配置均未找到 WIL 导入目标，已在新模块声明 find_package 并重跑。

### 本地边界复核

Windows 10 19042 只做静态检查。用 check_deps 对基准与本次的 include 和 CMake 跨模块直连去重，原有 140 条均保留，新增 5 条均为图中新服务的已登记向下引用。白名单、模块地图及契约无变化。移除新服务和对应测试注册即恢复原调用图。三个产品入口都未引用新服务，未启用时不打开文件或创建窗口、线程、计时器和轮询。

`src/apps`、`src/ui`、`src/features`、`src/engine`、`resources` 前后树一致。页面登记文件均为 `1081586`，可见清单仍为通用、任务栏、诊断和关于。导航、搜索、托盘、快捷键、旧路由、读屏及主题预览均无新增入口。纯后端范围只确认没有提前开放。四态入口、截图、中英文、键盘、读屏和设备读回留至有真实动作的联调。没有绘制、动画、暂停或解码路径，帧预算、P95、掉帧比例及暂停观察不适用。未运行 Win11 原生桌面、实际断电或 ARM64 硬件测试。


### 云端验证

[实施提交 a665450](https://github.com/hu-1029/GlassPill/commit/a6654504063900721f65109d855e493ce7342379) 对应 [Build #241](https://github.com/hu-1029/GlassPill/actions/runs/52465801118)，版本 1.0.0.241，Windows Server 2025。复核两个 x64 日志中的全部 10 个新增用例，均通过。

| 环境及原始日志 | 实测结果 |
|---|---|
| [Lint](https://github.com/hu-1029/GlassPill/actions/runs/52465801118/job/162305380080) | 320 个源码文件、36 个 CMake 文件零违规，20 项依赖工具自测通过。clang-format 18.1.8 与 R6 校验通过 |
| [x64 Debug](https://github.com/hu-1029/GlassPill/actions/runs/52465801118/job/162305380166) | 463/463 通过，另 9 项重复验证通过。新增用例编号 58、269–277，五处中断共 0.70 秒 |
| [x64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52465801118/job/162305379963) | 462/462 通过，另 9 项重复验证通过。新增用例编号 58、268–276，五处中断共 0.61 秒 |
| [ARM64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52465801118/job/162305379693) | 交叉编译、版本和封包检查通过。未在设备上运行 |

### 故障注入与恢复读回

[事务测试](../../../tests/unit/services/profile/change_journal_test.cpp) 使用随机 GUID 隔离目录和真实文件。[存储测试](../../../tests/unit/base/config/private_file_test.cpp) 验证用途隔离与损坏拒绝。测试构建号 22621 和能力位是合成输入，不声明设备支持。

| 用例与预期 | 读回与撤销 |
|---|---|
| FiveInterruptions，初始字段为 3 和缺失，目标均为 9 | 在预检后、日志落盘写前、首项写后、首项确认后和发布清理后让子进程直接退出，退出码 73。各由两个新进程依次恢复。前四组均为 3 和缺失，版本 0。最后一组均为 9，版本 1。第二次恢复全部 S_FALSE，前后字段文件逐字节相同。每组另一个进程均不能抢占已有写者 |
| CrashPreservesUserValueConflictSnapshotAndUndo，事务 10 生效后事务 11 写入 20，用户将首项改成 42 | 重开拒绝继续提交。首次恢复报告冲突，第二次无写入。保留首项 42、次项 9、事务 10 的两项快照及首项冲突。再次撤销事务 10 只移除次项 |
| ConcurrentWritersLateAndRepeatedReceipts，并发争写、提前、错号、重复、迟到和缺失回执 | 仅一个成功，另一个忙。提前与错号拒绝，重复确认 S_FALSE，缺回执拒绝发布，迟到拒绝。旧基线不得撤销，正确基线撤销后重放拒绝 |
| DiskFullBeforeIntentAfterWriteAndDuringRecovery，在保护文件替换边界注入 ERROR_DISK_FULL | 待提交日志失败时字段写入 0 次。首项重试只写 1 次。回执、还原及清理分别失败，禁止新事务和部分读回。解除故障后恢复两次，字段替换共 3 次尝试，含一次失败。重新提交并撤销成功 |
| ExecuteRestoresFirstFieldOnSecondWriteOrPublicationFailure，第二项写入和最终发布分别失败 | 两次均返回磁盘满，两个字段均恢复缺失，再执行成功且撤销恢复。未实际占满系统盘 |
| UninstallRestoresEarliestOriginalAndSkipsReleasedOwnership，连续两笔提交，用户重写同值 15，第三笔中断 | 先回退未完成的第三笔，再还原首项为存在的空串，次项保留用户的 15。报告冲突，第二次卸载恢复无写入 |
| RejectDuplicateKeysChangedPlanAndNoOpOwnership，重复字段、计划变更、相同值 | 拒绝重复或改变计划，取消成功。相同值不取得所有权，卸载保留用户值。字段 99 未自动生效 |
| PersistThreeProbeOutcomesByBuildAndCapability 和 ProbeAndBaselineMustStillMatchAtCommit | 重开读回已验证、不支持、探测失败及证据。修订改变要求重探，构建或适配器改变拒绝旧证据，取消后无残留。过期清单拒绝 |
| ExclusiveAcrossReplacementAndRejectsCopiedOrDamagedBytes | 文件替换期间独占。拒绝复制到另一用途的字节和截断文件，忽略遗留临时文件。合法记录可重新打开 |
