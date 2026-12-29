# B00-S6 · 共用动画、材质参数与降级层次

本步交付离线可验证的公共参数、数值计算和窗口适配接口。前置 [B00-S2](../../contracts/profile-v2.md) 的 [67d200f / #238](https://github.com/hu-1029/GlassPill/actions/runs/52460483762) 已验收。基准 `354b5ae` 包含精简版 `d1519db`。

## 调用边界

```mermaid
flowchart TD
  C["调用方 · 本步为离线测试"] --> V["contracts/settings · VisualSpec 与能力判定"]
  C --> P["base/math · SamplePixels 整数像素、ABGR"]
  C --> W["ui/framework · SampleWindow 浮点 DIP、RGBA"]
  P --> T["base/math · Transition、Box、MixArgb"]
  W --> T
  W --> S["调用方持有的本地 Canvas 或 VisualSurface"]
  V --> A["B00-S2 · ProfileTarget 与 CapabilityProbe"]
```

- [VisualSpec v1](../../contracts/settings/include/gp/contracts/settings/visual_spec.h) 只传数值。固定 32 字节，依次为版本、长度、微秒时长、衰减系数、ARGB、材质编号、圆角和位移幅度。末两项单位为 1/256 DIP。独立于旧任务栏存储键及枚举，不改 ProfileV2 和共享状态。调用方先检查外层消息长度和会话，再复制完整值并验证。版本或长度不符返回 ERROR_REVISION_MISMATCH。时长超过 10 秒、衰减超过 32、圆角超过 4096 DIP、位移超过 256 DIP、非位移材质携带位移或未知材质均返回 E_INVALIDARG。
- `ResolveVisualSpec` 只产生当次有效参数和能力差异。探测方按模块、系统构建及修订、架构、视图、适配器版本、屏幕键和能力位保存 [CapabilityProbe](../../contracts/settings/include/gp/contracts/settings/profile_capabilities.h)。持久化可由宿主使用 [RecordProbes / LookupProbe](../../services/profile/README.md)，数学库和窗口框架都不访问存储。探测失败、不支持、已验证和未探测分别保留，必需能力仍由配置预检裁决。只有当前证据且有源图时允许选择位移参数。缺源或减少动画时退到已验证的系统背景，再退到不透明纯色。高对比度强制使用系统背景色。减少动画、高对比度及材质降至纯色均立即到达目标。每次以原始请求重新求值，恢复能力不会丢失用户选择。
- [纯数学接口](include/gp/base/math/visual.h) 接收单调微秒时钟和按值复制的几何、颜色。调用方把有效时长和衰减传给 `Retarget`，将圆角除以 256、填色传入目标帧。零衰减沿用三次缓出，1 至 32 是临界阻尼响应在有限时长上的归一化系数。颜色按预乘透明度插值后还原。圆角裁到短边一半，命中左上包含、右下排除。反向在同一时间戳重采样，`Stop` 冻结当前值。旧于该段起点的命令和无效几何返回 false。无效缩放及像素溢出不会改写输出。
- 每个进程独立拥有时间线与设备。系统合成侧取四边独立舍入的物理像素和 ABGR，不依赖 UI。自有窗口用 [SampleWindow](../../ui/framework/include/gp/ui/framework/visual.h) 得到 DIP、RGBA、圆角与命中区域。超出 ±1,048,576 DIP 或非法输入返回 E_INVALIDARG。调用方保留原始参数、几何和探测输入，返回值不借用输入缓冲区。
- [VisualPresenter](../../ui/framework/src/visual.cpp) 每个表面一个实例。设备丢失时释放设备、停在当前帧、在独立表面显示不透明纯色，然后只重建一次。重建或重放失败时再次保证纯色，返回失败 HRESULT。后续仅应外部重绘请求显示静态内容并返回 S_FALSE，直到调用方确认设备替换后调用 `DeviceReplaced`。普通错误直接返回，静态表面失败时不尝试重建。调用方负责释放表面、验证新设备和决定何时请求下一帧。
- 既有 `Animation::Advance` 和 `Rect::Contains` 复用公共三次缓出和矩形判定。新增的材质计划和设备恢复接口没有改接设置中心的现有交换链。没有新增窗口、后台线程、计时器、专用控件或可见操作。原生合成接入、实际位移来源及 GPU 运行结果由对应功能步骤另行验证。

## 复核方法

[数学测试](../../../tests/unit/base/math/visual_test.cpp) · [参数测试](../../../tests/unit/contracts/settings/visual_spec_test.cpp) · [双适配器与故障测试](../../../tests/unit/ui/framework/visual_test.cpp)

1. 向两个独立时间线传入同一参数与时钟。起点为 (-108.25, 3.5, 15.25, 47, 6)，终点为 (35.75, -25, 250.25, 61.25, 16)，最后一项为圆角。时长 150,000 微秒，衰减 0、6、32。经过时间为 0、1、4167、8333、75000、149999、150000、160000 微秒。分别以 96、120、144、192、288 DPI 比较四边、半径和颜色通道。每项误差上限为 1 个物理像素。
2. 40,000 微秒反向、50,000 微秒中断，在旧截止时间之后再次读取。禁止跳到被取消的终值。恢复时从已冻结帧重新定向。另测零时长、大时间戳、负坐标、透明端点、非数值、溢出、重复请求、边缘命中和零面积。
3. 分别提供可用、明确不支持、失败、无证据、更新构建及更新适配器的输入。撤去源图、启用减少动画和高对比度，再撤回策略。复核有效参数和原始请求。
4. 在独立 8×8 内存表面注入设备移除与重置。P 表示呈现，X 释放，S 纯色，R 重建。重建前检查全部 64 个像素的透明度，失败后读回填色。用连续失败、内存耗尽、拒绝访问和静态填充失败作反例。

### 适用范围

本机 Windows 10 19042 仅做源码、依赖、数值和产物静态检查。独立按双精度计算轨迹、单精度模拟窗口边缘，再就近舍入物理像素，120 组中起止点最大差 0，全部样本最大差 1。云端单测另行对 C++ 两条路径逐项断言。样本使用两份独立状态，未启动原生桌面或执行实际跨进程渲染。

前后 `src/apps`、`src/features`、`src/engine`、控件声明及资源一致。页面注册文件均为 `1081586`，可见清单仍是通用、任务栏、诊断、关于。导航、托盘、搜索、快捷键、旧路由、读屏和预览均无新增入口。实际动作的四态可见性、截图、双语、键盘与读屏留至相应功能接入。本步无连续呈现源，绝对时间取样和静态回退不自行调度下一帧。60 秒掉帧率、绘制 P95 以及暂停后 30 秒观察不适用。未测真实 GPU 丢失、Win11 原生桌面或 ARM64 硬件。

### 证据

2026-12-29，Codex 执行并复核原始日志。[22f94a2](https://github.com/hu-1029/GlassPill/commit/22f94a205995b16d5657c1f299106c0958f8d83b) 对应 [Build #243](https://github.com/hu-1029/GlassPill/actions/runs/52470183785)，版本 1.0.0.243，Windows Server 2025。

| 构建及原始日志 | 实测 |
|---|---|
| [Lint](https://github.com/hu-1029/GlassPill/actions/runs/52470183785/job/162319699034) | 324 个源码、37 个 CMake 文件零违规。20 项依赖规则自测、clang-format 18.1.8 及 R6 同步校验通过 |
| [x64 Debug](https://github.com/hu-1029/GlassPill/actions/runs/52470183785/job/162319699593) | 475/475，无跳过。新增测试 24–27、97–99、353–357，另 9 项重复验证通过 |
| [x64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52470183785/job/162319699435) | 474/474，无跳过。新增测试 24–27、96–98、352–356，另 9 项重复验证通过 |
| [ARM64 Release](https://github.com/hu-1029/GlassPill/actions/runs/52470183785/job/162319699328) | 交叉编译、版本和封包检查通过 |

两份 x64 日志均可按下表名称检索。表中为上方输入与预期对应的实际断言结果。

| 用例 | 实测与恢复 |
|---|---|
| VisualMath | 4 条曲线各 1,001 次取样单调有界。透明红到蓝的中点为 0x800000FF。大时间戳、半开边界、反向和中断通过。无效输入拒绝且原输出不变 |
| VisualSpecTest | 32 字节布局通过，错误版本、长度、材质和能力位被拒绝。位移不支持时退到已验证背景，背景探测失败后退到静态纯色。构建或适配器变化使两项旧证据均失效。关闭高对比度后原请求完整恢复 |
| WindowVisual.BothAdaptersMatchPhysicalEdgesAndHitGeometry、ReverseStopAndReducedMotionKeepAdaptersInSync | 120 组几何样本误差均不超过 1 个物理像素，通道一致。命中、反向、取消及减少动画通过，旧终值未重新生效 |
| WindowVisual 设备故障三例 | 首次丢失 PXSRP，成功恢复到中断帧。连续丢失 PXSRPXS，再次请求只追加 S，读回 0xFF112233。设备更换后读回原始 0x33112233。重建内存不足保留静态帧，拒绝访问及纯色失败不重建 |
| 相邻回归 | 既有 FrameworkControls.AnimationReversesFromCurrentPosition 及 JournalTest.PersistThreeProbeOutcomesByBuildAndCapability 在两个 x64 任务均通过 |

按依赖扫描器对源码和 CMake 的直接边去重，原 145 条边全部保留，仅新增已登记的 `ui/framework → base/math`。数学库无外部模块依赖。禁用新适配器不创建任何绘制活动。旧路径恢复只需还原原控件缓出与矩形判定，撤去新目标及测试，无设置迁移。

对 [#242](https://github.com/hu-1029/GlassPill/actions/runs/52467279607) 与 #243 的 Release 测试包先核对 Actions ZIP 摘要，再用 pefile 只读比对 `bin/GlassLoader.dll` 的普通和延迟导入库名。x64 前后均 47 项，ARM64 均 48 项，同架构排序后逐项一致。未导入 d2d1、dwrite、dcomp、d3d11 或 dxgi。#243 的 x64、ARM64 测试包产物编号分别为 18124007572 和 18123491560。
