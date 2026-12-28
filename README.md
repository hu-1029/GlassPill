# <img src="logo/glasspill-horizontal.svg" width="296" alt="GlassPill">

GlassPill 是开源的 Windows 11 任务栏外观增强工具。支持系统默认、透明、纯色和亚克力，可为桌面、最大化窗口、开始菜单、搜索和任务视图分别设置材质和颜色。

## 许可证

GlassPill 采用 [GNU 通用公共许可证第 3 版](LICENSE)，仅适用第 3 版（`GPL-3.0-only`）。第三方组件保留各自的[许可证和版权声明](THIRD_PARTY_NOTICES.txt)。另见[依赖审计](docs/releases/license-audit.md)和[隐私说明 / Privacy notice](docs/releases/PRIVACY.md)。

分发基于 GlassPill 的修改版时，请按 GPL 第 3 版许可该作品，保留相关声明并注明修改及日期。分发二进制文件时，请按许可证第 6 条向接收者提供获取完整对应源码的途径。

## 状态

**v1.0 就绪** · [v1.0.0 发布说明](docs/releases/v1.0.0.md) · [发布检查单](docs/releases/release-checklist.md)

请从[最新发布页](https://github.com/hu-1029/GlassPill/releases/latest)顶部选择 x64 或 ARM64 安装包。实机测试范围与待复验项目见[任务栏验收记录](docs/testing/taskbar_transparency.md)和[性能报告](docs/testing/performance-report.md)。

## 构建规划书与执行控制台

- **交互式执行控制台（带一键复制 AI 指令按钮与进度勾选框）**：[docs/roadmap/index.html](docs/roadmap/index.html)
- **总体构建思路与 17 大板块进度总览**：[docs/roadmap/README.md](docs/roadmap/README.md)
- **执行 AI 开工必读规范**：[docs/roadmap/00-执行约定.md](docs/roadmap/00-执行约定.md)

## 支持系统

Windows 11 22H2 及以后（Build ≥ 22621），x64 / ARM64。

## 架构概览

| 层 | 目录 | 说明 |
|---|---|---|
| L4 | `src/apps` | 可执行入口：`GlassLoader.dll`、`GlassPill.exe`、`GlassPillSettings.exe` |
| L3 | `src/features` | 功能模块，彼此完全隔离 |
| L2 | `src/engine` | explorer 内基础设施：安全、挂钩、符号、DWM、Shell、XAML、运行时 |
| L2 | `src/services` / `src/ui` | 用户进程侧：注册、注入、自启、更新 / 设置界面框架 |
| L1 | `src/contracts` | 跨进程契约：ID、设置项、IPC 结构 |
| L0 | `src/base` | 与业务无关的基础库 |

**模块职责、依赖铁律、改动影响速查表** → [docs/architecture/module-map.md](docs/architecture/module-map.md)

## 构建

由 GitHub Actions [构建并测试](.github/workflows/build.yml)，再通过[发布流水线](.github/workflows/release.yml)生成两个架构的安装包、完整对应源码和校验清单。调试符号单独加密归档。构建编号以各自的流水线为准。

详细设计见 [docs/architecture/implementation_plan.md](docs/architecture/implementation_plan.md)。
