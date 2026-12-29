# L3 features：功能模块

> **旧版四个预留模块已停止排期。** 仅保留沿革，不据此开发。见 [R6 正式规划](../../docs/roadmap/README.md)。

每个功能都是独立模块，**彼此之间禁止依赖**：改一个功能，绝不影响另一个功能。

| 模块 | 版本 | 说明 |
|---|---|---|
| `_template` | — | 新功能模板 |
| `taskbar_transparency` | v0.1 | 透明任务栏 |
| `context_menu` | 历史预留，已停用 | 经典右键菜单 |
| `start_menu` | 历史预留，已停用 | 经典开始菜单 |
| `explorer_ui` | 历史预留，已停用 | 资源管理器美化 |
| `taskbar_classic` | 历史预留，已停用 | 自绘经典任务栏 |

## 统一结构

```text
<名称>/
├─ README.md     职责、用到的引擎能力、支持的 Build
├─ rules/        与系统版本相关的数据（XAML 规则、符号名、特征码）；系统更新时只改这里
└─ src/
   ├─ feature.cpp   实现 IFeature（Start / Stop / OnSettingsChanged / IsSupported）
   └─ ...           私有实现
```

## 新增一个功能 = 只改四处

1. 复制 `_template` 为 `<名称>`
2. 新增 `src/contracts/settings/<名称>.h`
3. 新增 `src/apps/settings/pages/<名称>/`
4. 在 `src/apps/loader/src/feature_list.cpp` 加一行登记

可以依赖：`engine/*`、`contracts`、`base`。禁止依赖：其他 feature、`services`、`ui`、`apps`。
