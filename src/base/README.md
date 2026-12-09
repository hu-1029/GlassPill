# L0 base：基础库

与业务无关的通用能力，可以拿到任何 Windows 项目复用。**不允许依赖本仓库的任何其他模块。**

| 模块 | 负责 | 不负责 |
|---|---|---|
| `core` | 错误处理（HRESULT、Result）、字符串转换、作用域守卫、断言 | 任何 Shell 知识 |
| `os` | 真实系统版本、进程和模块枚举、路径、注册表封装、文件版本 | 判断功能是否支持 |
| `log` | 分级滚动日志、按模块打标签、崩溃时刷盘 | 日志上报 |
| `ipc` | 共享内存、命名事件、命名管道的通用封装 | 具体消息内容（在 `contracts/ipc`） |
| `config` | 类型化读写设置、变更订阅、版本迁移框架 | 具体设置项（在 `contracts/settings`） |

模块之间的依赖：`core` ← `os` ← `log` / `ipc` / `config`

完整规则见 [module-map.md](../../docs/architecture/module-map.md)。
