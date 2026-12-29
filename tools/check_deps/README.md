# GlassPill 依赖铁律自动检查工具 (`check_deps`)

本工具检查 `src/` 下的模块登记、C/C++ 字面 include、模块 CMakeLists.txt 中的 `gp_add_*` 和 `target_link_libraries` 直接依赖。GitHub Actions 的 `lint` 同时运行扫描和自测。详见[模块地图](../../docs/architecture/module-map.md)与 [ModuleBoundary](../../docs/architecture/module-boundary.md)。宏、动态加载、生成器表达式、业务归属、跨进程语义和运行行为须另行复核。

## 规则配置

全部依赖边界以数据形式保存在 [rules.json](rules.json) 中，脚本本身不硬编码模块关系：

- `layers`：五层架构层级编号（`base=0`、`contracts=1`、`engine/services/ui=2`、`features=3`、`apps=4`）。
- `forbidden_pairs`：禁止互相依赖的模块/层对（R2 功能间隔离、R3 进程边界隔离）。
- `module_allowed_deps`：键逐项登记源目录和可引用的目标。先审查模块地图，再加精确键和最小权限，值中的通配符只覆盖已登记目标。
- `pure_modules`：纯计算模块的标准头清单。模块内引号头须可在本地解析。
- `explorer`：Loader、原生功能及其可达公共库禁止的网络头与链接库。
- `library_headers`：按头文件归属复核第三方库链接。
- `third_party_owners`：第三方头文件独占归属目录（R8，且禁止泄露到模块的公开 `include/` 中）。
- `exempt`：豁免目录（`tools/**`、`tests/**`）。

## 本地运行

在仓库根目录执行（需 Python 3.11+，仅依赖标准库）：

```powershell
# 扫描当前仓库
python tools/check_deps/check_deps.py

# 运行工具自身单元测试
python -m unittest discover tools/check_deps/tests -v
```

也可通过参数检查指定目录或自定义规则文件：

```powershell
python tools/check_deps/check_deps.py --root . --rules tools/check_deps/rules.json
```

## 如何阅读报告

- **通过**：退出码为 `0`，输出扫描文件统计：
  ```text
  [check_deps] OK: 未发现依赖铁律违规（已扫描 12 个源码文件、5 个 CMakeLists.txt）。
  ```
- **存在违规**：退出码为 `1`，每条违规按「`文件:行号 规则编号 说明`」格式单行输出：
  ```text
  src/engine/hook/include/gp/engine/hook/leak.h:1 R8 第三方头文件 'detours/detours.h'（匹配 'detours/'）仅允许出现在 [src/engine/hook/src] 中
  src/apps/loader/src/entry.cpp:1 R9 Explorer 禁止网络头: WinInet.h
  ```
- **未完成检查**时返回 `2`，先核对根目录、规则与读取错误。不能把探测失败计作通过。

### 规则编号速查

| 编号 | 含义 | 修复建议 |
|---|---|---|
| `R1` | 反向向上依赖（低层引用高层） | 将共享定义下沉至 `contracts` 或 `base`，或改用回调/接口解耦 |
| `R2` | 功能模块之间互相依赖 | 提取公共能力至 `engine` 或 `contracts`，保持功能模块独立 |
| `R3` | 跨进程边界依赖（`engine` ↔ `services`/`ui`、`services` 间互依） | 通过 `contracts` 共享结构与 IPC/注册表通信，禁止直接引用 |
| `R5` | 引用其他模块的私有 `src/` 或相对路径越出本模块根 | 仅 `#include <gp/<层>/<模块>/...>` 公开头文件 |
| `R8` | 第三方头文件出现在非归属目录或公开 `include/` 中 | 用 pimpl 隐藏第三方类型，并将其移回对应归属模块的 `src/` |
| `R9` | Explorer 路径引用网络头或链接网络库 | 移至有权限的用户进程服务。WinHTTP 头保留 R8 归属诊断 |
| `PURE` | 纯计算模块引入外部头或库 | 只传数值，界面适配留在上层 |
| `UNREGISTERED` | 未登记层、模块、目标或无归属源码 | 先确认边界与归属，禁止用通配键补漏 |
| `ALLOWLIST` | 同层或跨层引用了未在 `module-map.md` 中授权的模块 | 确认是否必要；确需调整架构时须先在 `问题记录.md` 裁决并更新 `module-map.md` |
