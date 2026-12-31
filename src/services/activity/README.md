# B00-S5 · 空闲、全屏、锁屏与节能调度

R6 必需项，**[隔离 Win11 x64 实测通过](B00-S5.md)**。基线 94103a1 包含 d1519db 和 [B00-S4 三屏验收记录](../displays/B00-S4.md)。原有 Shell 状态用于 Explorer 内部，不能作为服务依赖。沿用 DisplaySnapshot v1、DisplayEpoch、ValidateDisplays 和 ProbeOutcome。新增 [ActivityState v1 与 ActivityGate](../../contracts/ipc/include/gp/contracts/ipc/activity.h) 和 [ActivityPolicy 与 Monitor](include/gp/services/activity/activity.h)，没有改动已发布的字段、共享节或对象名。

## 调用边界与所有权

```mermaid
flowchart LR
    T[组装方或隔离测试] -->|传入已验证的快照| M[services/activity · Monitor]
    T -->|借用顶层窗口转交消息| M
    M --> W[当前会话、前台可见边界、用户活动和电源通知]
    M --> O[base/os 与 base/core]
    M --> P[ActivityPolicy]
    P --> C[contracts/ipc · DisplaySnapshot 与 ActivityState]
    P --> S[contracts/settings · ProbeOutcome]
    T -->|逐源分发状态值| R[各资源所有者]
    R -->|本地 ActivityGate| C
```

| 同一调用图 | 组装方 → Monitor | 模块 → 自有任务 |
|---|---|---|
| 启用前 | 无窗口、订阅、计时器或轮询 | 保持原状态 |
| 显式启用 | 借用当前消息线程顶层窗口和专用 WM_APP 消息。会话 1、用户活动及节能 2、进程外 WinEvent 5，计时器 0 | 每个源和任务所有者独立记账。零活动掩码不会产生启动操作 |
| 停用后 | 在同线程、窗口销毁前 Stop，解除订阅、撤销读回、丢弃迟到消息。预期订阅与计时器均为 0 | 关闭时 Cancel 并释放本模块资源。仅撤销某个原因时按最后有效状态恢复 |

产品路径没有组装此服务。只有隔离测试同时链接显示发布器与活动服务。两项服务之间无 include 或链接，未引入 engine、ui、features、网络或基础数学库依赖。两目录均已有边界登记，无规则变更。回退时撤销新头文件、库、测试及其构建登记即可，无持久化修改。

## 输入、输出和失败处理

- 在同一消息线程调用 Start、Handle、SetManual、Stop。窗口的 WTS 注册由本次 Monitor 独占。启动先校验快照、系统构建、修订和架构，注册失败回滚。Handle 返回 S_OK 表示重新读回分发，S_FALSE 表示忽略。Start 和 SetManual 成功后也须立即读回。禁止把窗口句柄和服务对象跨进程发送。
- 一次策略会话绑定一个显示世代。按世代和当前 GDI 源名读取，依据物理边界判定。复制屏共用源，身份键 0 不能推断持久绑定。全局和单源手动暂停分别保存，只有两者均释放才清除 Manual。换代时组装方先撤销旧任务并 Stop，使用新快照重新探测和绑定，不能按旧位置移交暂停或恢复资格。
- 以 [WTS 锁定标志](https://learn.microsoft.com/en-us/windows/win32/api/wtsapi32/ns-wtsapi32-wtsinfoex_level1_w)、连接状态与协议区分锁屏、离线和远程。用[用户活动和节能通知](https://learn.microsoft.com/en-us/windows/win32/power/power-setting-guids)跟随系统空闲超时和唤醒。电源初值与低电量读 [GetSystemPowerStatus](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-getsystempowerstatus)。低电量取离线供电且电池标志为低或危急。系统减少动画、休眠、节能和低电量各占一位。
- 前台须非桌面、可见、未最小化、未被 DWM 隐藏。用 DWM 可见物理边界完整覆盖目标屏作为无边框全屏判据，覆盖两屏则两屏都停。只到工作区、差一个像素或跨屏一条窄边都不算。避免 [GetWindowRect 的不可见边框与 DPI 虚拟化](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getwindowrect)。[通知查询](https://learn.microsoft.com/en-us/windows/win32/api/shellapi/ne-shellapi-query_user_notification_state)仅记录提示，无权决定暂停。
- Inspect 分别按会话、前台、电源、用户活动、动画与通知给出当前世代、构建、修订、架构、序列、原始 HRESULT 及 Verified、Unsupported 或 Failed。结论只在当前策略内存中有效。S_OK 代表本次读取成功，ERROR_NOT_SUPPORTED 或 E_NOTIMPL 表示不支持，其余包括 E_PENDING 均未验证。必要读数失败保留上一有效暂停位并加 Unavailable，阻止恢复。首条用户活动通知前也按此处理。收到有效读数后重算。探测成功不授予设置入口。
- ActivityState 为 112 字节定长值，包含版本、长度、会话和世代、递增序列、源名、键、暂停原因集合及受限工作。错误版本返回 ERROR_REVISION_MISMATCH，未知源 ERROR_NOT_FOUND，错误位、长度或回执 E_INVALIDARG，错代、错源及过期序列 ERROR_RETRY。无效快照透传校验错误。只处理连续采样、解码、呈现与重绘，系统要求的重绘单记。
- 所有者逐源调用 Plan，传入自己正在运行的工作位，串行执行返回的 pause 或 resume，再对成功的位 Confirm。失败位不能冒充已停或已恢复，需记录并重试。用户关闭工作即 Cancel 对应位。全部原因解除后，只有被本策略成功暂停且未撤销的任务有恢复资格。每个新世代使用新 Gate。

## 验证记录 · 2026-12-30

执行和日志复核为 Codex。工作机 Windows 10 19042，仅作源码、格式和证据检查。未连接到隔离 Win11，仓库自托管运行器数为 0。未在本机编译或实测。依据 B00-S1 白名单检查 343 个源码文件与 41 个 CMake 文件，通过全部 20 项依赖检查器自测。clang-format 18.1.8 检查通过，中英文各 201 条一致。

[代码提交 b2f2a95](https://github.com/hu-1029/GlassPill/commit/b2f2a959d3e807ff0c988f93312c23daf97e9890) 对应 [Build #261](https://github.com/hu-1029/GlassPill/actions/runs/52707904158)，版本 1.0.0.261。以下按 GitHub Actions 的 windows-latest 矩阵记录。原生测试标记为 integration，不计入默认单测。

| 云端任务 | 结果 | 完整二进制归档 SHA-256（GitHub 报告） |
|---|---|---|
| [Lint](https://github.com/hu-1029/GlassPill/actions/runs/52707904158/job/163122698861) | 通过 | 无二进制产物 |
| [x64 Debug](https://github.com/hu-1029/GlassPill/actions/runs/52707904158/job/163122698101) | 514/514 通过，0 跳过 | `1d562b559633d8732b3588445f607061a4b5b810b61f785fe9071694010fa411` |
| [x64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52707904158/job/163122698492) | 513/513 通过，0 跳过 | `29c6772ae20714fd409eadb5346906943e21063effba32e94b85e73c9785148d` |
| [ARM64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52707904158/job/163122698535) | 编译、封包通过，硬件未测 | `4eb35dd068012b37cc4e285f9a995ab0264437d8f7bfbae540a246063a9eaf2c` |

核对 [Debug JUnit](https://github.com/hu-1029/GlassPill/actions/runs/52707904158/artifacts/18222844349) 与 [Release JUnit](https://github.com/hu-1029/GlassPill/actions/runs/52707904158/artifacts/18222872935) 的归档摘要及用例名。差集仅 Debug 的 BaseI18nTest.LogsMissingKeyInDebugBuild。两者均执行并通过下列 6 项，故障日志截断前的计数一致。

| 用例 | 预期与验证范围 |
|---|---|
| [契约 2 项](../../../tests/unit/contracts/ipc/activity_test.cpp) | 拒绝错长度、错版本、未知位、错键、错源、重放。采样和解码停用成功，呈现未确认，重绘原先未运行。中途取消解码后只恢复采样，旧回执拒收 |
| [屏幕和叠加 2 项](../../../tests/unit/services/activity/activity_test.cpp) | 负坐标和混合 DPI、复制组、切前台、工作区和差一像素，跨两屏时两屏同时停。仅通知提示不暂停。解锁、唤醒、节能解除、全局和单屏手动撤销分别核对位集合 |
| 探测与换代 1 项 | 会话拒绝访问为 Failed，电源不支持为 Unsupported，用户活动读取为 Verified。拒绝非法矩形和 33 个目标。停用两次，再以不同构建和世代启动，旧读数失效 |
| 故障回放 1 项 | 两轮合成输入，目标屏全屏时跨过 1920 个模拟帧，另一屏独立计数。前台切出同时电源探测失败，均保持停止。恢复电源探测后核对四种工作和帧增量 |

下表摘自 x64 Debug JUnit 的 ActivityPolicyTest.ReplayFailureAndUndoWithIndependentFrameCounters。单位为合成帧计数。JUnit 在 1024 字节截断该用例标准输出，第二轮按断言结果记录，未补写截断日志。

| 序列 | 输入和预期 | 原因 A / B | 运行掩码 A / B | 计数 A / B |
|---|---|---|---|---|
| 2 | 两屏已运行 | 0 / 0 | 15 / 15 | 60 / 60 |
| 3 | 前台完整覆盖 A，仅 A 停止 | 2 / 0 | 0 / 15 | 60 / 1980 |
| 4 | 切出，同时注入电源错误 80070005，两屏暂停 | 512 / 512 | 0 / 0 | 60 / 1980 |
| 5 | 撤销故障，两屏恢复 | 0 / 0 | 15 / 15 | 61 / 1981 |

### 界面范围

基线和代码提交的 Git 目录树一致。设置 afafeb1、宿主 574daa5、界面 396f095、功能 91b22a9、资源 9b1b898。[正式页面注册](../../apps/settings/src/page_registry.cpp)仍为通用、任务栏、诊断、关于。无新导航、搜索、托盘、快捷键、旧路由、读屏、主题预览或占位。关闭与恢复入口未改。缺动作、仅后端、联调且支持、撤回四态中，本步仅交付后端，不声明已联调。只有将来具备对应已验收动作的第三态才可开放。双语键盘、读屏和四态可见性截图随对应界面复验，本次无新增操作。

## 隔离 Win11 复验步骤

只在 Build ≥ 22621 的隔离交互式 Win11 客户端上运行。核对同一构建的 x64 归档摘要，解压完整二进制归档。记录 GPU 与驱动、系统构建、修订、架构、显示布局、刷新率、缩放、电源、候选摘要和复核人。先保留启用前截图及句柄、计时器和可见项清单，结束后在同一布局复查。录像和原始日志留在受控机。

```powershell
$env:GP_ACTIVITY_ISOLATED_WIN11 = '1'
.\gp_test_services_activity_native.exe --gtest_filter=ActivityNative.IsolatedDualScreen
```

[原生用例](../../../tests/unit/services/activity/native_test.cpp)使用独立显示映射和两个不同逻辑源，各有一个 16×16 不激活的测试窗口。仅测试端发起重绘，日志记录成功提交的 RedrawWindow 请求，无法单凭它证明物理呈现。每轮 120 秒，45–80 秒自动叠加源 0 的手动暂停。以输出边界定位两屏，不在中途改拓扑。分轮执行，保留原始输入时间和事件序列。

| 轮次 | 输入 | 必查读回 |
|---|---|---|
| A | 两屏先工作。约第 6 秒在源 0 进入无边框游戏，保持 35 秒，切回普通窗口。第二轮换源 1 | 目标屏 2 秒内停，随后 30 秒计数不增，另一屏递增。切前台后只有未受限的源恢复 |
| B | 第 6 秒锁屏，保持 35 秒，解锁唤醒。另测休眠、空闲与输入恢复 | 两屏分别记录原因和最后一次提交。解除一项不得清除其他位 |
| C | 第 40 秒启用节能，约第 75 秒撤回。再测先手动后节能，节能跨过第 80 秒 | 先撤节能时源 0 等手动解除，先撤手动时两屏等节能解除。结束前恢复原设置 |
| D | 单独复验远程连接、断开、回到本机会话及故障恢复 | 检查会话和拓扑是否变化，换代即丢弃旧结果并重新取样。缺少设备能力单列 |

按[性能预算](../../../docs/roadmap/05-验收与性能.md)对照同一时钟的外部事件、最后提交、30 秒静止区间和恢复读回。核对无后台采样、解码或自主重绘，系统重绘单记。自动断言只覆盖手动窗口期、计数恢复和关闭，交互动作须逐轮提供旁证。停用后静置 60 秒核对句柄、计时器及截图差异。没有生产动画或解码器，本步不报告动画 60 秒掉帧率和 P95，后续接入真实持续动画时按 1000 ÷ 目标刷新率复验。未见已冻结的 B20-S1 候选值。
