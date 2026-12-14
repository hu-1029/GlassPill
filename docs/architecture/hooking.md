# 从符号声明到安全卸载

开发功能时，先确定要拦截的调用范围，再决定是否需要解析私有符号。本文用 [hook_target](../../tests/fixtures/hook_target/hook_target.cpp) 和 [端到端测试](../../tests/unit/engine/hook_chain_test.cpp) 说明如何验证一次完整的内联挂钩。示例仅作用于测试进程自己的 DLL。

| 需求 | 入口 | 影响范围 |
|---|---|---|
| 拦截一个已确认签名的函数 | `MakeHook` 构造 `HookSpec` | 进程内经过该函数入口的调用，已内联的调用不会经过入口 |
| 只替换指定模块的一项命名导入 | `IatHookSpec` | 经该模块对应导入槽发起的调用 |
| 替换已知 COM 接口的方法 | `VtableHookSpec` | 共享同一虚表槽的所有实例，按槽地址防重。方法索引须由接口定义确认 |

三个类型可以放进同一组 `HookDefinition`。IAT 和虚表替换函数须启用 CFG，保留准确签名。需要函数入口时，`ResolveVtableMethod` 可以读取并校验已知槽的地址。不要根据一个实例假定虚表只归它使用。

## 一次冷启动和一次缓存命中

```mermaid
sequenceDiagram
    participant F as 功能
    participant E as engine/symbols
    participant C as 请求文件、事件与缓存
    participant H as 宿主 RequestProcessor
    participant P as 本地 PDB
    participant K as HookRegistry
    F->>E: ResolveAsync(模块、符号、可选规则)
    E->>E: 等待模块加载，计算 ModuleIdentity
    E->>C: 按 cacheKey 和符号名查询 RVA
    alt 缓存中有可执行 RVA
        E-->>F: Cache，模块基址 + RVA
    else 冷启动，无特征码命中且宿主在线
        E->>C: AppendRequests，触发请求事件
        C-->>H: 唤醒处理线程
        H->>H: 按模块分组，重新读取文件并核对身份
        H->>P: 按 PDB 名、GUID 和 Age 找文件
        P-->>H: PdbParser 查询 RVA
        H->>C: 原子保存缓存，清理已处理请求，触发响应事件
        C-->>E: 重新读取缓存并校验可执行节
        E-->>F: 引擎线程回调 HostResolved 或 NotFound
    end
    opt 必需地址可用且功能仍启用
        F->>K: InstallGroup
        F->>F: PublicCompute → detour → 原函数
        F->>K: UninstallGroup
        K-->>F: 恢复入口，等待回调排空，返回 HRESULT
    end
```

### 谁负责哪一步

- **功能层**在 `rules/` 中声明 `SymbolRequirement`。每条包含模块文件名、符号名、是否修饰、按架构区分的兜底规则和可选标记。按声明下标读取回调结果。停用期间到达的回调要检查功能生命周期，避免重新装钩。
- **[engine/symbols](../../src/engine/symbols/include/gp/engine/symbols/symbol_resolver.h)** 深拷贝需求，监听尚未加载的模块，合并请求，异步等待响应。结果切片和名称视图只在回调内有效。需要保存名称时复制字符串。保持目标模块和引擎线程存活，先销毁解析器再停止线程。
- **[base/pe](../../src/base/pe/include/gp/base/pe)** 提供映像解析、模块身份、特征码扫描、请求队列和偏移缓存。缓存键包括小写文件名、架构、时间戳、映像大小和 PDB 签名。跨进程保存 RVA，使用时加上本进程模块基址，避免地址随机化带来的偏差。
- **[contracts](../../src/contracts/ipc/include/gp/contracts/ipc/symbol_protocol.h)** 定义共享状态和协议。[对象名](../../src/contracts/ids/include/gp/contracts/ids/ids.h) 由双方共用。默认请求文件为 `%LOCALAPPDATA%\GlassPill\cache\symbol-requests-v1.txt`，缓存为同目录的 `symbols-v1.cache`。两个文件各有命名互斥体，事件只负责唤醒。
- **[services/symbol_resolver](../../src/services/symbol_resolver/include/gp/services/symbol_resolver)** 在宿主校验磁盘上的模块身份。优先使用 `<localStore>\<pdbName>\<GUID><Age>\<pdbName>`，缺失时由宿主下载。解析器串行访问 dbghelp，以符号地址减去假基址得到 RVA。请求文件只传模块路径、缓存键和名称。当前宿主按名称开头的 `?` 或 `@` 识别修饰名，其余先查未修饰名，失败再查修饰名。
- **[engine/hook](../../src/engine/hook/include/gp/engine/hook/hook_registry.h)** 管理事务、目标防重、原函数指针和排空。引擎与宿主在产品中分属不同进程，只有测试在同一进程组装两端。引擎不联网，也不加载宿主解析库。

## 挂钩与撤销

测试声明 `InternalAdd` 和 `?Compute@Calculator@test_fixture@gp@@QEBAHH@Z`。后者是测试 DLL 中非虚成员函数的 MSVC x64 修饰名。两个地址都须位于模块的可执行节，且与缓存的 RVA 对应。挂钩前先核对函数原型、调用约定和异常规范，解析出地址本身无法证明签名正确。

还要确认原函数可作为 CFG 间接调用目标。拆除时原函数槽会从跳板恢复为入口，尚在运行的 detour 可能读到恢复后的指针。测试 DLL 通过函数指针调用 `InternalAdd`，让编译器保留合法的间接调用入口，同时保持函数未导出。对于只被直接调用的私有函数，不能单凭 PDB 命中就认定可安全回调，未确认前应停用对应挂钩。

```cpp
using Add = int(int, int) noexcept;
Add* g_original = nullptr;
constexpr char kGroup[] = "hook_chain";

int AddHook(int lhs, int rhs) noexcept
{
    GP_HOOK_GUARD(kGroup);
    return g_original(lhs, rhs) + 1000;
}
```

1. 将已校验的地址赋给 `g_original`。用 `MakeHook("InternalAdd", g_original, AddHook)` 构造条目，交给 `InstallGroup`。事务提交后，原函数指针槽指向跳板。函数、指针槽和模块须保持有效，安装期间禁止手工改写槽位。
2. 每个 detour 首行使用相同组名的 `GP_HOOK_GUARD`，仅在守卫内调用原函数。可能重入时使用 `ReentrancyGuard`，二次进入直接调用原函数。回调内避免锁等待、同步 IO 和抛出异常，禁止在回调或 `DllMain` 中管理挂钩。
3. 功能停用时先阻止新的安装，再调用 `UninstallGroup`。事务逆序恢复入口，随后等待该组活动调用归零，成功才回收跳板。需要知道是否可以释放资源时逐组检查返回值。`UninstallAll` 按组逆序执行，单组失败仍继续。

## 失败时如何降级

| 现象 | 处理 |
|---|---|
| 缓存损坏、RVA 落在不可执行节 | 文件格式或 CRC 校验失败按空缓存处理。无效 RVA 导致该模块缓存失效，重新解析，禁止直接调用旧地址 |
| 缓存未命中但有当前架构的唯一特征码命中 | 返回 `Pattern`。在没有负缓存且宿主未明确离线时，仍向宿主请求以便下次命中缓存。多处命中放弃该规则 |
| 共享状态明确显示 `hostPid == 0`，无可用兜底 | 返回 `NotFound`，记录离线原因。共享状态不存在时仍可尝试请求。等待响应默认最多 120 秒，由线程池处理 |
| 模块身份不符、PDB 不可用或响应超时 | 本轮无地址时跳过依赖该符号的功能。查找失败写入的负缓存值为 `0xFFFFFFFF`，不能用作地址。可选项缺失只关闭对应分支 |
| 入口无效、重复目标、事务失败 | 检查 `InstallGroup` 的 HRESULT 和日志中的组名、条目名，整组回滚。不要假定其中部分已生效 |
| 卸载返回 `S_FALSE` 或拆除失败 | 前者表示该组未安装。拆除失败保留登记与资源，查明原因后重试 |
| 卸载返回 `HRESULT_FROM_WIN32(ERROR_TIMEOUT)` | 入口已恢复，等待 2 秒仍有活动调用。引擎保留跳板，调用方继续保留相关资源和模块，不得强制卸载 |

## 离线复现与排查

在同一次 x64 构建的 `bin` 目录中放齐 DLL、完整 PDB、测试程序和 `sym_probe.exe`。下载 CI 产物时，PDB 在独立的 `-symbols` 压缩包中。测试自动用 GUID 隔离目录、共享状态、事件和互斥体，按 `BuildLocalPdbPath` 复制 PDB，并将远端地址置空。测试退出时清理临时目录。

```powershell
.\gp_test_engine_hook_chain.exe --gtest_filter=HookChain.* --gtest_repeat=3 --gtest_break_on_failure
.\sym_probe.exe info .\gp_hook_target.dll
```

在已配置并构建的 CI 工作区根目录可单独连续重跑。遇到第一次失败即停止。

```powershell
ctest --preset x64-release -R '^HookChain\.' --repeat until-fail:3 --timeout 45 --no-tests=error
```

| 检查点 | 预期与定位方法 |
|---|---|
| 首次解析 | 两项均为 `HostResolved`。若失败，先看 `[symbols]` 和 `[symbol_resolver]`，核对两端目录、对象前缀、cacheKey 及本地 PDB 目录。确认 DLL 和 PDB 来自同一次链接 |
| 缓存复用 | 在第二次解析前断点查看 `paths.cacheFilePath`，用 `sym_probe.exe cache <路径> --module gp_hook_target` 核对两条 RVA。宿主停止后两项应为 `Cache`，地址不变，请求队列为空 |
| 调用结果 | `PublicCompute()` 从 42 变为 1042，卸载后恢复 42。用 `Snapshot()` 的模块和偏移对照缓存，在 `AddHook` 设断点检查参数和原函数槽 |
| 并发撤销 | 8 个线程持续调用，10 秒内完成 100 轮装卸，结果只允许 42 或 1042。若卡住，暂停全部线程，检查 `[hook]` 日志、`CallGuard::ActiveCount` 和回调栈。计时期间的调试暂停也会占用预算 |

更多查询方法见 [sym_probe 使用说明](../../tools/sym_probe/README.md)。手工使用 `search` 或 `resolve` 时先按上述目录结构预置 PDB 并指定 `--store`，缺失文件时工具会尝试联网。此用例覆盖自建 DLL 和本地 PDB。系统模块的符号可用性、ABI 和 Win11 实际行为仍需单独校准。
