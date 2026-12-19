# xaml_dump 任务栏 XAML 可视树导出工具

用于在 Windows 11 上导出 `explorer.exe` 中任务栏的完整 XAML 可视树及关键属性（尺寸、透明度、可见性、边距、画刷类型与颜色、子元素数量等），保存为格式化 UTF-8 JSON，供各版本规则校准（如 B11-S2）使用。

工具由两个同目录文件组成：

- `xaml_dump.exe`：命令行控制端，定位 `Shell_TrayWnd` 所属的 `explorer.exe`，首次运行时通过 `InitializeXamlDiagnosticsEx` 注入 `xaml_dump_tap.dll`，发出导出信号并等待完成，最后将输出文件路径打印到标准输出。
- `xaml_dump_tap.dll`：独立的进程内 XAML 诊断 TAP DLL，使用独立工具 CLSID（`{8F4B2C91-5E3A-4D72-A6B1-39C0E74F18D4}`，不占用产品 CLSID），复用 `engine/xaml` 的 `Tap` 与 `ElementMirror`，收到导出信号后在各元素所属 UI 线程批量采集属性并写入 JSON。

## 基本用法

从 GitHub Actions 构建产物（`GlassPill-x64-release` 或 `GlassPill-arm64-release`）中确保 `xaml_dump.exe` 与 `xaml_dump_tap.dll` 位于同一目录，在**普通用户权限（非管理员）**终端中运行：

```powershell
# 导出完整任务栏可视树到默认目录：%LOCALAPPDATA%\GlassPill\dumps\xaml-<build>.<ubr>-<时间>.json
.\xaml_dump.exe

# 按类型或名称关键词过滤（忽略大小写子串匹配，保留匹配元素及其完整祖先链）
.\xaml_dump.exe --filter Background

# 指定自定义输出路径（相对路径会自动解析为当前目录的绝对路径）
.\xaml_dump.exe --out .\taskbar-tree.json

# 组合使用并自定义等待超时（毫秒）
.\xaml_dump.exe --filter TaskbarFrame --out D:\dumps\frame.json --timeout 45000
```

### 命令行参数

| 参数 | 说明 | 默认值 |
|---|---|---|
| `--filter <关键词>` | 仅导出 `type` 或 `name` 包含该关键词（忽略大小写）的元素及其从根节点到该元素的完整祖先链。支持 `--filter=<关键词>` 写法。 | 无（导出全树） |
| `--out <路径>` | 指定 JSON 输出文件路径，缺失的父目录会自动创建。支持 `--out=<路径>` 写法。 | `%LOCALAPPDATA%\GlassPill\dumps\xaml-<build>.<ubr>-<YYYYMMDD-HHMMSS>.json` |
| `--timeout <毫秒>` | 等待导出的最长时间，合法范围 `1..600000`。支持 `--timeout=<毫秒>` 写法。 | `30000` |
| `-h`, `--help` | 打印帮助信息并退出。 | — |

### 退出码与输出约定

- 退出码 `0`：导出成功，标准输出（UTF-8）仅打印最终写入的 JSON 绝对路径（便于脚本直接捕获，例如 `$path = .\xaml_dump.exe`）。
- 退出码 `1`：运行时错误（如找不到 `Shell_TrayWnd`、缺失 `xaml_dump_tap.dll`、注入权限不足、等待超时或写文件失败），诊断信息写入标准错误。
- 退出码 `2`：命令行参数非法。

### 跨进程信号说明

- 导出请求事件：`Local\GlassPill.XamlDump.Request`（自动重置事件）。
- 导出完成事件：`Local\GlassPill.XamlDump.Done`（手动重置事件）。
- 若未通过 `xaml_dump.exe` 传递自定义路径而直接触发 `Local\GlassPill.XamlDump.Request`，`xaml_dump_tap.dll` 会自动将完整可视树写入默认路径 `%LOCALAPPDATA%\GlassPill\dumps\xaml-<build>.<ubr>-<YYYYMMDD-HHMMSS>.json` 并置位 `Local\GlassPill.XamlDump.Done`。

## 注意事项

1. **必须与 `explorer.exe` 保持相同的完整性级别（Integrity Level）运行**：
   - Windows 桌面 `explorer.exe` 默认以普通用户（Medium IL）运行。请**不要**在「以管理员身份运行」的终端中执行 `xaml_dump.exe`，否则 `InitializeXamlDiagnosticsEx` 或跨进程命名事件可能返回 `E_ACCESSDENIED`（`0x80070005`）或注入失败。
2. **TAP 会常驻 `explorer.exe` 直到重启 `explorer.exe`**：
   - Windows XAML Diagnostics 框架不支持在运行期安全卸载已注入的 TAP DLL。首次执行 `xaml_dump.exe` 后，`xaml_dump_tap.dll` 会留在 `explorer.exe` 进程中直到 `explorer.exe` 重启。
   - 在 `explorer.exe` 重启前再次运行 `xaml_dump.exe`，工具会自动检测已有实例并直接发送导出信号，不会重复调用 `InitializeXamlDiagnosticsEx`。
   - 采集完成后如需解除 DLL 文件占用（例如覆盖更新 `xaml_dump_tap.dll`），重启 `explorer.exe` 即可：
     ```powershell
     Stop-Process -Name explorer -Force
     ```
3. **仅面向 Windows 11 任务栏（XAML Islands）**：
   - 需在真实 Windows 11 桌面会话下运行；无任务栏的 Windows Server / 无头环境中 `Shell_TrayWnd` 不存在，工具会直接报错退出。

## JSON 输出格式示例

```json
{
  "schemaVersion": 1,
  "generatedAt": "2026-12-15T14:30:05",
  "processId": 4812,
  "os": {
    "major": 10,
    "minor": 0,
    "build": 26100,
    "ubr": 2605,
    "displayVersion": "24H2",
    "editionId": "Professional",
    "arch": "x64"
  },
  "filter": "Background",
  "stats": {
    "totalElements": 312,
    "exportedElements": 4,
    "inspectedElements": 4,
    "rootCount": 1,
    "uiThreadCount": 1
  },
  "roots": [
    {
      "handle": 140703123456,
      "type": "Taskbar.TaskbarFrame",
      "name": "TaskbarFrame",
      "threadId": 5120,
      "inspected": true,
      "actualWidth": 1920.0,
      "actualHeight": 48.0,
      "opacity": 1.0,
      "visibility": "Visible",
      "margin": {
        "left": 0.0,
        "top": 0.0,
        "right": 0.0,
        "bottom": 0.0
      },
      "background": null,
      "fill": null,
      "childCount": 1,
      "matched": false,
      "children": [
        {
          "handle": 140703123520,
          "type": "Windows.UI.Xaml.Controls.Grid",
          "name": "RootGrid",
          "threadId": 5120,
          "inspected": true,
          "actualWidth": 1920.0,
          "actualHeight": 48.0,
          "opacity": 1.0,
          "visibility": "Visible",
          "margin": {
            "left": 0.0,
            "top": 0.0,
            "right": 0.0,
            "bottom": 0.0
          },
          "background": null,
          "fill": null,
          "childCount": 3,
          "matched": false,
          "children": [
            {
              "handle": 140703123584,
              "type": "Taskbar.TaskbarBackground",
              "name": "Background",
              "threadId": 5120,
              "inspected": true,
              "actualWidth": 1920.0,
              "actualHeight": 48.0,
              "opacity": 1.0,
              "visibility": "Visible",
              "margin": {
                "left": 0.0,
                "top": 0.0,
                "right": 0.0,
                "bottom": 0.0
              },
              "background": {
                "type": "Windows.UI.Xaml.Media.AcrylicBrush",
                "color": "#FF202020",
                "opacity": 1.0,
                "tintOpacity": 0.8,
                "tintLuminosityOpacity": 0.85,
                "backgroundSource": "HostBackdrop",
                "fallbackColor": "#FF202020"
              },
              "fill": null,
              "childCount": 2,
              "matched": true,
              "children": [
                {
                  "handle": 140703123648,
                  "type": "Windows.UI.Xaml.Shapes.Rectangle",
                  "name": "BackgroundFill",
                  "threadId": 5120,
                  "inspected": true,
                  "actualWidth": 1920.0,
                  "actualHeight": 48.0,
                  "opacity": 1.0,
                  "visibility": "Visible",
                  "margin": {
                    "left": 0.0,
                    "top": 0.0,
                    "right": 0.0,
                    "bottom": 0.0
                  },
                  "background": null,
                  "fill": {
                    "type": "Windows.UI.Xaml.Media.SolidColorBrush",
                    "color": "#CC202020",
                    "opacity": 1.0
                  },
                  "childCount": 0,
                  "matched": true,
                  "children": []
                }
              ]
            }
          ]
        }
      ]
    }
  ]
}
```

## 字段说明

### 顶层字段

| 字段 | 类型 | 说明 |
|---|---|---|
| `schemaVersion` | integer | 导出格式版本号，当前为 `1`。 |
| `generatedAt` | string | 本地导出时间，格式 `YYYY-MM-DDTHH:MM:SS`。 |
| `processId` | integer | 被采集的 `explorer.exe` 进程 PID。 |
| `os` | object | 系统版本信息：`major`、`minor`、`build`、`ubr`、`displayVersion`、`editionId`、`arch`（`x64`/`arm64`/`x86`/`unknown`）。 |
| `filter` | string \| null | 本次使用的 `--filter` 关键词；全量导出时为 `null`。 |
| `stats` | object | 统计信息：`totalElements`（镜像总元素数）、`exportedElements`（导出元素数）、`inspectedElements`（成功在 UI 线程读取实时属性的元素数）、`rootCount`（根节点数）、`uiThreadCount`（涉及的 UI 线程数）。 |
| `roots` | array | 可视树根节点列表（主屏与副屏任务栏等 XAML 岛各自成根）。 |

### 元素节点字段（`roots[]` 及递归 `children[]`）

| 字段 | 类型 | 说明 |
|---|---|---|
| `handle` | integer | XAML 诊断分配的 64 位 `InstanceHandle`。 |
| `type` | string | 元素类型全名（如 `Windows.UI.Xaml.Shapes.Rectangle`、`Taskbar.TaskbarFrame`）。 |
| `name` | string | 元素的 `x:Name` / `FrameworkElement.Name`，未命名时为空字符串 `""`。 |
| `threadId` | integer | 拥有该元素的 XAML UI 线程 ID。 |
| `inspected` | boolean | 是否成功在所属 UI 线程读取了实时属性；若对象非 `FrameworkElement`、已被释放或 UI 线程不可用则为 `false`。 |
| `actualWidth` | number | `FrameworkElement.ActualWidth`（DIP）。 |
| `actualHeight` | number | `FrameworkElement.ActualHeight`（DIP）。 |
| `opacity` | number | `UIElement.Opacity`（`0.0..1.0`）。 |
| `visibility` | string | `UIElement.Visibility`，取值为 `"Visible"`、`"Collapsed"` 或 `""`（未读取到时）。 |
| `margin` | object | `FrameworkElement.Margin`，包含 `left`、`top`、`right`、`bottom` 四个数值字段（DIP）。 |
| `background` | object \| null | 适用于 `Panel`、`Border`、`Control`、`ContentPresenter` 的 `Background` 画刷快照；未设置或无此属性时为 `null`。 |
| `fill` | object \| null | 适用于 `Shape`（如 `Rectangle`）的 `Fill` 画刷快照；未设置或无此属性时为 `null`。 |
| `childCount` | integer | 该元素在实时可视树中的**真实直接子元素数量**（即使启用 `--filter` 裁剪了 `children`，此字段仍反映真实子元素数）。 |
| `matched` | boolean | **仅在启用 `--filter` 时出现**：`true` 表示该节点直接命中过滤关键词，`false` 表示仅作为祖先链节点被保留。 |
| `children` | array | 直接子节点列表（与 XAML 子顺序一致；启用 `--filter` 时仅包含位于命中链路上的子节点）。 |

### 画刷对象字段（`background` / `fill`）

| 字段 | 类型 | 适用画刷 | 说明 |
|---|---|---|---|
| `type` | string | 全部 | WinRT 运行时类名（如 `Windows.UI.Xaml.Media.SolidColorBrush`、`Windows.UI.Xaml.Media.AcrylicBrush`、`Windows.UI.Xaml.Media.LinearGradientBrush`）。 |
| `color` | string \| null | `SolidColorBrush` / `AcrylicBrush` | `#AARRGGBB` 大写十六进制颜色：`SolidColorBrush` 为 `Color`，`AcrylicBrush` 为 `TintColor`，其他画刷为 `null`。 |
| `opacity` | number | 全部 | `Brush.Opacity`。 |
| `tintOpacity` | number | `AcrylicBrush` | `AcrylicBrush.TintOpacity`。 |
| `tintLuminosityOpacity` | number | `AcrylicBrush` | `AcrylicBrush.TintLuminosityOpacity`（仅当系统显式设置时出现）。 |
| `backgroundSource` | string | `AcrylicBrush` | `AcrylicBrush.BackgroundSource`（`"HostBackdrop"` 或 `"Backdrop"`）。 |
| `fallbackColor` | string | `AcrylicBrush` / `XamlCompositionBrushBase` | `#AARRGGBB` 格式的回退颜色（`FallbackColor`）。 |
| `gradientStops` | array | `GradientBrush` | 渐变停靠点数组，每项为 `{ "offset": <number>, "color": "#AARRGGBB" }`。 |

## B11 实机端点修正

诊断端点由目标 XAML 运行时发布，工具按 VisualDiagConnection1..3 尝试连接，不能使用客户端自造的唯一字符串。实测见[基线报告](../../docs/research/win11-baselines/build-26300.md)。
