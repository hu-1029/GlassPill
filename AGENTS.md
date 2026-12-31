# GlassPill 执行入口

**只执行 [R6 正式版](docs/roadmap/README.md)。** 每次开工先读 [执行约定](docs/roadmap/00-执行约定.md)、当前板块的同号步骤及其前置，再核对 [模块边界](docs/architecture/module-map.md)。

- 只在 docs/roadmap 顶层当前板块查找任务。编号与标题必须同时匹配。旧 B14–B17 已停用，现为桌面图标、苹果风格桌面、桌面分区、小组件。旧指令与现行标题冲突时不得套用编号，先说明差异。
- 以板块 Markdown 的状态、证据和依赖为准。历史步骤、旧版设计、浏览器试排和桌面副本均不能替代正式验收。当前分支若缺少 R6，先核对默认分支的正式入口。
- 允许先做后端与公共控件。对应功能验收后才写专用界面，真实联调通过后才显示。未完成的操作不留灰项、入口和占位。
- 更新进度按执行约定第 9 节，从本版维护源重建看板。禁止用旧脚本或旧规划表覆盖 R6。

## 同步 GitHub 时同步桌面规划表

**每次在开发机上同步 GitHub，都要同步当前用户桌面的 `GlassPill-构建规划表.html`。** 首次克隆、换电脑、拉取、合并或推送后都要检查，即使 Git 提示已是最新也要执行。

1. 在同步后的主工作区根目录，按[执行约定第 9 节](docs/roadmap/00-执行约定.md)用当前 R6 维护源重建看板，运行 `python scripts/roadmap/render.py --check` 校验。不得用旧发布分支的看板覆盖桌面。
2. 用 PowerShell 的 `[Environment]::GetFolderPath('DesktopDirectory')` 定位实际桌面。脚本默认写入仓库上级，若上级目录并非桌面，生成时加 `-NoDesktop`，再将 `docs/roadmap/index.html` 复制到实际桌面并命名为 `GlassPill-构建规划表.html`。
3. 用 `Get-FileHash` 比对桌面文件与仓库看板的 SHA-256。两者一致后才能报告同步完成。若生成、复制或校验失败，分别说明 Git 和桌面规划表的同步状态。
