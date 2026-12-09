# GlassShell

对标 StartAllBack 的 Windows 11 外观增强套件（工作代号）。

## 状态

🚧 工程初始化阶段：模块划分与依赖规则已确定，底层代码尚未编写。

## 支持系统

Windows 11 22H2 及以后（Build ≥ 22621），x64 / ARM64。

## 架构概览

| 层 | 目录 | 说明 |
|---|---|---|
| L4 | `src/apps` | 可执行入口：`GlassLoader.dll`、`GlassShell.exe`、`GlassShellSettings.exe` |
| L3 | `src/features` | 功能模块，彼此完全隔离 |
| L2 | `src/engine` | explorer 内基础设施：安全、挂钩、符号、DWM、Shell、XAML、运行时 |
| L2 | `src/services` / `src/ui` | 用户进程侧：注册、注入、自启、更新、授权 / 设置界面框架 |
| L1 | `src/contracts` | 跨进程契约：ID、设置项、IPC 结构 |
| L0 | `src/base` | 与业务无关的基础库 |

**模块职责、依赖铁律、改动影响速查表** → [docs/architecture/module-map.md](docs/architecture/module-map.md)

## 构建

本地不编译，由 GitHub Actions 云端构建（流水线待接入）。

详细设计见 [docs/architecture/implementation_plan.md](docs/architecture/implementation_plan.md)。
