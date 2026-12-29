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
| 隔离 Hyper-V Win11 | 三屏原生读回、常驻发布与恢复记录见下文 |

| 验证项 | 输入和预期 |
|---|---|
| [逐屏换算](../../../tests/unit/contracts/ipc/display_snapshot_test.cpp) | 3 组横竖及负坐标矩形 × 96、144、192 DPI × 屏幕和工作区 × 每矩形 16 个边界点，合计 288 次。要求往返整数坐标相等。零 DPI、越界工作区、非数和溢出须拒绝 |
| [显示服务](../../../tests/unit/services/displays/displays_test.cpp) | 同型号不同数值序列号生成不同键，重新读取同设备键相同。校验错误返回 ERROR_CRC，无序列号返回 ERROR_NOT_SUPPORTED。交换顺序不改变键。复制组、重复键及冲突后仅剩一屏均使用全局 |
| 构建与能力 | 绑定探测拒绝访问返回 Failed，复制组为 Unsupported，几何可读为 Verified。修订和世代更新、错误会话均不得沿用旧结果 |
| 撤销和恢复 | 阻塞第 1 代，刷新后立即读 E_PENDING。旧结果丢弃，第 2 代 E_ACCESSDENIED，目标数和旧键清零。第 3 代交换顺序后恢复 102、101。停止两次读 ERROR_CANCELLED，重启后不接收旧代 |
| [Shell](../../../tests/unit/engine/shell/monitor_test.cpp) 与[宿主](../../../tests/unit/apps/host/host_test.cpp) | 已匹配源取键 92，换代或换源丢弃。身份不支持返回键 0 和重新绑定请求。两条显示与工作区通知应分别触发一次回调 |

## 隔离 Win11 三屏复验 · 2026-12-29

在 Hyper-V Windows 11 x64 交互桌面执行，原生测试报告 build 26300.10251。使用 [#255 x64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52519588173) 的 GlassPill.exe、原生用例及三组单测，版本 1.0.0.255。解压前核对上表归档摘要，原生测试程序 SHA-256 为 `1f74361d63efe6f92977a58b01902b77899ccf898a9615974aee2ffe95921112`。[#256](https://github.com/hu-1029/GlassPill/actions/runs/52525205975) 为 1881be7 文档提交，四项检查通过。来宾只带本步宿主和测试程序，未部署 Explorer 加载器。未运行发布流程。

控制台 1024×768，64/1 Hz。另两屏由 [Virtual Display Driver 26.12.3.103](https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/tag/26.12.3) 提供，型号字段同为 `36-94-37-13`，60/1 Hz。下表 D 编号仅用于对照当次 GDI 源名。独立读取 Windows 活动路径和有效 DPI，同时通过只读映射检查常驻宿主的世代、目标、身份和位置。每个场景另起原生用例，以独立发布器核对工作区四边、DPI、逐目标工作区右下内点往返及停止状态。运行日志和截图保留在来宾 ProgramData 下对应批次目录，未上传桌面图像或硬件序列号。

### 第一轮 GlassPill-S4-20261229-213225

三组筛选测试共 9 项通过（契约 2、服务 4、Shell 3）。其中包含 288 个合成边界点、迟到回调、拒绝访问后恢复和旧代失效。以下 10 次原生测试均成功，29 个实际目标的采样点往返误差均为 0 物理像素。

| 场景 | 宿主世代 | 预期及读回 |
|---|---|---|
| 初始扩展 | 1 | 3 个源，96 DPI，横向起点 0、1024、2944。静置 5 秒前后均为 175 句柄、CPU 累计 0.046875 秒，世代不变 |
| 左侧和上方 | 5 | 两副屏原点 (−1920, 0)、(0, −1080)，工作区下界 1032、−48 |
| 混合缩放 | 8 | 左屏 144 DPI，工作区下界随之变为 1008。另两屏仍为 96 DPI |
| 复制后扩展 | 16 → 18 | 3 条路径、2 个源，复制组均取 D2、全局键 0。恢复为 3 个源 |
| 断开、接入、快速重复 | 19 → 21 → 24 | 目标数 2 → 3 → 3。两同型虚拟屏键冲突，宿主始终返回 0 和 80070032。断开一屏时新进程仅见另一屏，单独探测得到 S_OK，不能据此覆盖常驻发布器的冲突记录 |
| 虚拟适配器 PnP 重启和最终复查 | 38 → 38 | 设备重启成功。由 D2/D3 变成 D4/D5，常驻宿主不复用旧绑定。旧路径回写及 DPI 查询均返回 87，含源名的逐字对照报 False。重新读取的几何、主副位置、工作区、刷新和 DPI 与初始一致 |
| 关闭 | 39 | 退出前 178 句柄，正常退出，持有旧映射的读者得到 800704C7、0 个目标 |

首轮旋转请求返回 87。1080p 的可用缩放档为 0 至 3，200% 需要第 4 档，未强设。分别保留设备能力限制和换代后失效的记录。

### 第二轮 GlassPill-S4-20261229-214121

重新采集 D1、D4、D5，确认 3 个目标，工作区与首轮基线完全一致。尝试为虚拟驱动增加高分辨率时，写入光盘复制的配置文件被拒绝。没有执行计划的高分辨率用例。宿主正常退出，第 2 代为取消状态，目标清零。截图对照中任务栏左右两区均一致，桌面区域存在差异。

### 第三轮 GlassPill-S4-20261229-220119

核对原配置摘要，确认文件带 ReadOnly、Archive 属性。临时解除只读，增加 2560×1440、1440×2560 和 1080×1920，重启来宾虚拟适配器后重新取活动路径。测试工具在重新指定目标模式时同步处理刷新分数和扫描顺序。此次模式和请求参数均有变化，不能把首轮 87 单独归因于驱动。GlassPill 程序未改动。

| 世代 | 实际布局和结果 |
|---|---|
| 1 → 24 | 两副屏切至 2560×1440，原点 (−2560, 0)、(0, −1440)。三屏 96、144、192 DPI，与常驻快照一致 |
| 26、34 | 分别读回 90° 和 270°，对应屏实际为 216 和 168 DPI。路径源模式报告 1440×2560，GDI 桌面矩形仍为 2560×1440。按 GDI 工作区验算，不再交换宽高，不将这两次计作竖向桌面 |
| 30 | 左侧 2560×1440 横屏 150%，上方 1440×2560 竖屏 200%。副屏工作区分别为 (−2560, 0, 0, 1368) 和 (0, −2560, 1440, −96) |
| 43 | 左侧 1440×2560 竖屏 200%，上方 2560×1440 横屏 150%。工作区分别为 (−1440, 0, 0, 2464) 和 (0, −1440, 2560, −72)。两个场景的控制台均保持 100% |
| 67 → 68 | 原配置 SHA-256 和文件属性核对一致。D8、D9 回到 1920×1080，起点 1024、2944，三屏均为 96 DPI。新源名不影响布局和冲突隔离。退出前 181 句柄，正常退出，快照 800704C7、0 个目标 |

三轮共 18 次原生测试、53 个目标读数，工作区右下内点最大往返误差为 0 物理像素，满足 ≤ 1 的要求。[逐次读回、异常和截图摘要](B00-S4.md)按来宾批次归档。第三轮 before、active、after 均保存在来宾，主屏启用前后对比为桌面区 27989 个像素不同、任务栏左区 0、右区 35。首轮也有差异。未控制窗口、光标和时钟，无法由截图确定差异原因，不主张整屏像素完全相同。关闭判据为宿主退出、映射撤销、配置与显示布局恢复。

## 范围与复现

设置中心目录树与 ed84551 同为 afafeb1，托盘代码同为 9a454e0。src/ui、src/features、resources 未变。通用、任务栏、诊断、关于四页不增入口。导航、搜索、快捷键、旧路由、读屏与主题预览无新增绑定。缺失、仅后端、联调且支持和撤回四态的真实操作及双语、键盘、读屏截图留到对应动作联调。无持续动画或暂停来源，掉帧、帧 P95 和暂停时限不适用。

核验 x64 归档后，在隔离 Win11 交互桌面启动 GlassPill.exe。按上表切换布局，每次等桌面稳定，设置进程环境变量 `GP_DISPLAYS_ISOLATED_WIN11=1`，运行 `gp_test_services_displays_native.exe --gtest_filter=DisplaysNative.IsolatedDesktopReadback`。该用例使用专属映射，不写设备配置，未计入云端单测。恢复布局后以 `GlassPill.exe /quit` 正常关闭，复查原映射。

本次按 R6 的隔离虚拟机路径验收。实测覆盖同型屏身份冲突及虚拟设备重枚举，不外推到实体线缆换口、不同序列号实物、切换主屏或 DWM 窗口可见边界。不同序列号的稳定性、故意阻塞旧回调和访问失败由可重复的单测覆盖。没有提前开放设置操作。
