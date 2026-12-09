# L4 apps：可执行入口

**只做组装**（创建对象、连接模块、进入消息循环），不写业务逻辑。

| 模块 | 产物 | 负责 | 运行位置 |
|---|---|---|---|
| `loader` | `GlassLoader.dll` | COM 服务对象入口、TAP 类工厂、启动 runtime；`src/feature_list.cpp` 是**唯一**登记所有功能的地方 | explorer.exe |
| `host` | `GlassShell.exe` | 托盘、守护 explorer 重启、兜底注入、安全模式提示 | 用户进程 |
| `settings` | `GlassShellSettings.exe` | 设置中心；`pages/<功能>/` 下每个功能一个设置页 | 用户进程 |

依赖关系：

- `loader` → `engine/runtime` + 所有 `features` + `contracts`
- `host` → `services` + `contracts` + `base`
- `settings` → `ui/framework` + `services` + `contracts` + `base`
