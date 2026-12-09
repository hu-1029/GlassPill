# GlassShell

对标 StartAllBack 的 Windows 11 外观增强套件（工作代号）。

## 状态

🚧 工程初始化阶段：已建立目录结构与本地 Git 仓库，底层代码尚未编写。

## 支持系统

Windows 11 22H2 及以后（Build ≥ 22621），x64 / ARM64。

## 架构概览

| 目录 | 说明 |
|---|---|
| `src/Common` | 公共静态库：系统版本检测、设置、日志、崩溃保护、模块接口 |
| `src/HookKit` | 挂钩框架：Detours 事务、微软符号解析、特征码扫描、偏移缓存 |
| `src/XamlKit` | 进程内 XAML 引擎：TAP、可视树跟踪、元素规则、GPU 动画 |
| `src/Runtime` | 引擎运行时：模块管理、设置订阅、异常隔离 |
| `src/Loader` | `GlassLoader.dll`：explorer 早期加载器（COM 服务对象） |
| `src/Modules` | 功能模块（首个：透明任务栏） |
| `src/Host` | `GlassShell.exe`：托盘、守护、兜底注入 |
| `src/Settings` | `GlassShellSettings.exe`：设置中心 |
| `tests` | 单元测试（GoogleTest） |
| `installer` | 安装包（后续） |
| `docs` | 设计文档 |

## 构建

本地不编译，由 GitHub Actions 云端构建（流水线待接入）。

详细设计见 [docs/implementation_plan.md](docs/implementation_plan.md)。
