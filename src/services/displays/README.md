# B00-S4 · 多显示器身份、坐标与缩放

R6 必需步骤。基线 ed84551 包含前置 B00-S2 的 [67d200f 与 Build #238](https://github.com/hu-1029/GlassPill/actions/runs/52460483762)。原 MonitorInfo 只有会话句柄与几何，ProfileV2.display 已定义全局键 0。本步保留已有字段，新增 [DisplaySnapshot v1](../../contracts/ipc/include/gp/contracts/ipc/display_snapshot.h)、[宿主发布接口](include/gp/services/displays/displays.h)及 [Shell 绑定解析](../../engine/shell/include/gp/engine/shell/monitor.h)。

## 边界与恢复

```mermaid
flowchart LR
    H[宿主已有广播窗口] -->|启动、显示变化、恢复| P[services/displays]
    P --> W[活动路径、设备信息、屏幕工作区及 DPI]
    P --> B[base/os 与 base/ipc]
    P -->|单写者| C[contracts/ipc · DisplaySnapshot v1]
    E[engine/shell] -->|只读快照值、校验世代| C
    E --> G[当前会话的 GDI 句柄]
    P --> S[contracts/settings · ProbeOutcome]
```

| 时点 | 宿主 → 发布器 → 共享节 | Shell → 屏幕 |
|---|---|---|
| 启用前 | 无工作项、无快照 | GDI 几何，不能绑定 |
| 启用时 | 复用已有窗口。系统事件立即撤销旧结果，线程池合并采集，过期结果丢弃 | 以当前源名和物理边界、工作区、主屏标记匹配，提交异步结果时复查世代 |
| 停止后 | 先发布取消，再排空工作项并释放映射。持有旧节的读者只能读到取消 | 回到 GDI 几何，不能使用旧绑定 |

services/displays 已在 B00-S1 白名单中登记。无服务互引，engine 不链接服务。无显示配置写入、窗口创建、定时器、持续轮询或渲染。上表为调用图和恢复预期，不能替代实机截图。宿主与引擎版本不匹配时保留原全局路径。回退代码时连同宿主、Shell 接线、独立契约及测试一起回退，无注册表迁移。

## 接口和数据寿命

- 宿主进程创建时间作为非零会话号。单一宿主线程串行调用 Start、Refresh、Stop，发布器持有工作项、共享节和冲突集合。Start 返回值只表示排队成功。读取时以快照的 status 为准。启动参数无效返回 E_INVALIDARG，系统错误保留 HRESULT。刷新立即发布 E_PENDING，失败清空目标，停止发布 ERROR_CANCELLED。停用后同一发布器再次启动继续递增世代。
- 独立 Local 映射沿用 base/ipc 的头部、访问控制和 SeqLock。v1 是 4136 字节定长值，最多 32 个活动目标，无指针、HMONITOR、设备路径或容器所有权转移。Shell 单次 TryRead，避免在 Explorer 内等待写者。版本错误为 ERROR_REVISION_MISMATCH，非法几何、计数、重复非零键等拒收。每次采样按 build、修订、架构和世代保存拓扑 status 和逐目标 identity。Inspect 分别给出 Topology 和 Binding 的 Verified、Unsupported、Failed。只代表本次读取能力，不授权设置页。更新系统、重连和设备变化后重新采样，不复用旧探测。
- [QueryDisplayConfig](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-querydisplayconfig) 只读活动路径，按源 GDI 名连接当前监视器。缓冲变化或两边不一致最多重采三次。通过[目标信息](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-displayconfig_target_device_name)定位设备，按 EDID 基块头、校验和、厂商、型号和非占位数值序列号生成 64 位键。此键含设备身份信息，不写诊断输出。仅有文本序列号时保守使用全局。连接器、型号、主副屏顺序和句柄均不能单独用于恢复。
- 同源复制、重复键、无可靠身份均返回全局 0 和 needsRebind。重复键在本次发布期间保持隔离，即使只剩一台。无唯一证据时保留原配置，不自动重写绑定。需要重新绑定的结果交给后续已验收的操作处理，本步无交互入口。失效世代、消失的句柄和布局不匹配均返回 ERROR_RETRY，调用方须丢弃结果并取新快照。无法观察到同时在线且报告完全相同硬件标识的设备，不能据单次读数证明它们为同一实物。
- 物理坐标为虚拟桌面绝对像素，矩形左上包含、右下排除。ToLogical 先减本屏左上，再乘 96 / dpi。ToPhysical 做逆运算，最后舍入一次；非法、非有限或溢出值返回 E_INVALIDARG。工作区同样逐角转换。显示边界已包含旋转，刷新率保存原始分数。窗口覆盖判定优先用 DWM 可见物理边界，失败回到 [GetWindowRect](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getwindowrect) 兼容路径。后者可能带不可见边框和 DPI 虚拟化，不能当作精确可见边界的验证证据。

## 验证记录

2026-12-29，执行与日志复核为 Codex。宿主 Windows 11 Build 26300 仅进行静态检查与隔离机管理，未运行产品。首稿 1246261 的 #253 被后续推送取消，不计入验收。

[上一轮 x64 Debug 的 JUnit](https://github.com/hu-1029/GlassPill/actions/runs/52517400110/job/162478107982) 在 f93138f 上 508 项中有 1 项失败。ShellMonitorTest.BindOnlyMatchingSourceAndGeneration 首次解析短名称时返回失败。原实现把缓冲区末字非零当作未终止，调试 CRT 可填充终止符之后的区域。[7a3baf8](https://github.com/hu-1029/GlassPill/commit/7a3baf8d7ca594ae7a8e098709eeb85f030a1e61) 改为在固定长度内寻找终止符，回归用例强制写入非零尾字，另测整个数组无终止符。新一轮为 [Build #255](https://github.com/hu-1029/GlassPill/actions/runs/52519588173)。

| 环境 | 结果 |
|---|---|
| Win11 26300 本地 | clang-format 18.1.8、依赖检查（339 个源码文件、40 个 CMake 文件）、20 项检查器自测和 R6 严格重建校验通过 |
| [Lint](https://github.com/hu-1029/GlassPill/actions/runs/52519588173/job/162485403094) | 通过。#255 产物版本 1.0.0.255，以下摘要为 GitHub 报告的完整归档 SHA-256 |
| [ARM64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52519588173/job/162485402613) | 编译和封包通过，无 ARM64 硬件运行结论。`a25e30e54a700de6378dfa5d0ed2249504c0a1118727995f3a5db9df7304734a` |
| [x64 Debug](https://github.com/hu-1029/GlassPill/actions/runs/52519588173/job/162485403427) | 单测和构建通过，包含上轮失败的绑定用例。`054595fb9c87ded0841e1881fe13f2e70bcfa322736df8d51bd845ae4d9bf0c6` |
| [x64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52519588173/job/162485403700) | 单测和构建通过。`5badd7616e93811f05ace0f06321028be6648dfbc108240088f93e3f5ec37fd2` |
| 隔离 Hyper-V Win11 | 已核对运行状态与桌面，未计入多显示器原生验收 |

| 验证项 | 输入和预期 |
|---|---|
| [逐屏换算](../../../tests/unit/contracts/ipc/display_snapshot_test.cpp) | 3 组横竖及负坐标矩形 × 96、144、192 DPI × 屏幕和工作区 × 每矩形 16 个边界点，合计 288 次。要求往返整数坐标相等。零 DPI、越界工作区、非数和溢出须拒绝 |
| [显示服务](../../../tests/unit/services/displays/displays_test.cpp) | 同型号不同数值序列号生成不同键，重新读取同设备键相同。校验错误返回 ERROR_CRC，无序列号返回 ERROR_NOT_SUPPORTED。交换顺序不改变键。复制组、重复键及冲突后仅剩一屏均使用全局 |
| 构建与能力 | 绑定探测拒绝访问返回 Failed，复制组为 Unsupported，几何可读为 Verified。修订和世代更新、错误会话均不得沿用旧结果 |
| 撤销和恢复 | 阻塞第 1 代，刷新后立即读 E_PENDING。旧结果丢弃，第 2 代 E_ACCESSDENIED，目标数和旧键清零。第 3 代交换顺序后恢复 102、101。停止两次读 ERROR_CANCELLED，重启后不接收旧代 |
| [Shell](../../../tests/unit/engine/shell/monitor_test.cpp) 与[宿主](../../../tests/unit/apps/host/host_test.cpp) | 已匹配源取键 92，换代或换源丢弃。身份不支持返回键 0 和重新绑定请求。两条显示与工作区通知应分别触发一次回调 |

## 复验范围

设置中心目录树与 ed84551 同为 afafeb1，托盘代码同为 9a454e0。src/ui、src/features、resources 未变。通用、任务栏、诊断、关于四页不增入口。导航、搜索、快捷键、旧路由、读屏与主题预览无新增绑定。缺失、仅后端、联调且支持和撤回四态的真实操作及双语、键盘、读屏截图留到对应动作联调。无持续动画或暂停来源，掉帧、帧 P95 和暂停时限不适用。

1. 在隔离 Win11 交互桌面解压对应完整 x64 归档，核对摘要。设置进程环境变量 `GP_DISPLAYS_ISOLATED_WIN11=1`，运行 `gp_test_services_displays_native.exe --gtest_filter=DisplaysNative.IsolatedDesktopReadback`。测试使用专属映射，记录系统版本、每屏几何、DPI、旋转、刷新分数、身份 HRESULT 和停止读回，不写设备配置。此 integration 用例不在云端单测内。
2. 在两台同型屏上记录型号、匿名设备代号、驱动、每轮源与键对应关系。扩展及复制、左右及上方负坐标、横竖、主副切换和 100/150/200% 组合逐屏执行，核对实际工作区与窗口可见边界，最大往返误差不得超过 1 个物理像素。
3. 保持宿主运行，断开、换端口、重接、再引入复制和身份冲突，记录事件前后世代、故意迟到的回调、全局降级及恢复。保留同设备启用前、启用中和停止后的画面、进程句柄及空闲采样。未完成之前保持阻塞，不能解锁 B00-S5。
