# L2 services：用户进程侧服务

**只在用户进程内运行**（宿主、设置中心、安装包），绝不进入 explorer。

| 模块 | 负责 | 使用者 | 状态 |
|---|---|---|---|
| `registration` | 注册和反注册早期加载器（COM 加 ShellServiceObjects）、检测注册状态 | 安装包、宿主、设置中心 | v0.1 |
| `symbol_resolver` | 响应引擎的符号请求：下载微软 PDB、dbghelp 解析、写偏移缓存 | 宿主、`tools/sym_probe` | v0.1 |
| `injector` | 兜底注入 `InitializeXamlDiagnosticsEx`、查找任务栏所属的 explorer | 宿主 | v0.1 |
| `autostart` | 宿主开机自启（用户级计划任务） | 宿主、设置中心 | v0.1 |
| [`profile`](profile/README.md) | 配置事务、条件撤销与独立恢复 | 用户进程按需组装 | B00-S3 后端 |
| [`updater`](updater/README.md) | 检查、下载、校验和安装更新 | 宿主、设置中心 | v0.3 |

只能依赖 `base`、`contracts`。服务之间互不依赖。
