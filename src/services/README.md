# L2 services：用户进程侧服务

**只在用户进程内运行**（宿主、设置中心、安装包），绝不进入 explorer。

| 模块 | 负责 | 使用者 | 状态 |
|---|---|---|---|
| `registration` | 注册和反注册早期加载器（COM 加 ShellServiceObjects）、检测注册状态 | 安装包、宿主、设置中心 | v0.1 |
| `symbol_resolver` | 响应引擎的符号请求：下载微软 PDB、dbghelp 解析、写偏移缓存 | 宿主、`tools/sym_probe` | v0.1 |
| `injector` | 兜底注入 `InitializeXamlDiagnosticsEx`、查找任务栏所属的 explorer | 宿主 | v0.1 |
| `autostart` | 宿主开机自启（用户级计划任务） | 宿主、设置中心 | v0.1 |
| `updater` | 检查、下载、校验和安装更新 | 宿主 | 以后 |
| `licensing` | 授权、激活、试用期 | 宿主、设置中心 | 以后 |

只能依赖 `base`、`contracts`。服务之间互不依赖。
