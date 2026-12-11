# GlassPill 依赖铁律自动检查工具 (`check_deps`)

本工具用于自动校验 `src/` 下所有 C++ 源码/头文件及模块 `CMakeLists.txt` 是否遵守 [docs/architecture/module-map.md](../../docs/architecture/module-map.md) 中定义的依赖铁律（R1–R8），并已接入 GitHub Actions 的 `lint` 门禁任务。

## 规则配置

全部依赖边界以数据形式保存在 [rules.json](rules.json) 中，脚本本身不硬编码模块关系：

- `layers`：五层架构层级编号（`base=0`、`contracts=1`、`engine/services/ui=2`、`features=3`、`apps=4`）。
- `forbidden_pairs`：禁止互相依赖的模块/层对（R2 功能间隔离、R3 进程边界隔离）。
- `module_allowed_deps`：按 `module-map.md` 第三节定义的模块级依赖白名单。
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
python tools/check_deps/check_deps.py --root D:\Desktop\GlassPill --rules tools/check_deps/rules.json
```

## 如何阅读报告

- **通过**：退出码为 `0`，输出扫描文件统计：
  ```text
  [check_deps] OK: 未发现依赖铁律违规（已扫描 12 个源码文件、5 个 CMakeLists.txt）。
  ```
- **存在违规**：退出码为 `1`，每条违规按「`文件:行号 规则编号 说明`」格式单行输出：
  ```text
  src/engine/hook/include/gp/engine/hook/leak.h:1 R8 第三方头文件 'detours/detours.h'（匹配 'detours/'）仅允许出现在 [src/engine/hook/src] 中
  src/features/start_menu/CMakeLists.txt:4 R2 features/start_menu -> features/context_menu (CMake 依赖 gp::feature_context_menu): 功能模块之间必须完全隔离，禁止互相依赖
  ```

### 规则编号速查

| 编号 | 含义 | 修复建议 |
|---|---|---|
| `R1` | 反向向上依赖（低层引用高层） | 将共享定义下沉至 `contracts` 或 `base`，或改用回调/接口解耦 |
| `R2` | 功能模块之间互相依赖 | 提取公共能力至 `engine` 或 `contracts`，保持功能模块独立 |
| `R3` | 跨进程边界依赖（`engine` ↔ `services`/`ui`、`services` 间互依） | 通过 `contracts` 共享结构与 IPC/注册表通信，禁止直接引用 |
| `R5` | 引用其他模块的私有 `src/` 或相对路径越出本模块根 | 仅 `#include <gp/<层>/<模块>/...>` 公开头文件 |
| `R8` | 第三方头文件出现在非归属目录或公开 `include/` 中 | 用 pimpl 隐藏第三方类型，并将其移回对应归属模块的 `src/` |
| `ALLOWLIST` | 同层或跨层引用了未在 `module-map.md` 中授权的模块 | 确认是否必要；确需调整架构时须先在 `问题记录.md` 裁决并更新 `module-map.md` |
