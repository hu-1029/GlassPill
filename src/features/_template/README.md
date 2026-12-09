# 功能模板

复制本目录作为新功能的起点，然后按 [features/README.md](../README.md) 的「新增一个功能 = 只改四处」操作。

| 项 | 填写 |
|---|---|
| 负责 | （这个功能做什么） |
| 不负责 | （明确划清边界，防止与其他功能重叠） |
| 支持 Build | （最低 Build） |
| 用到的引擎能力 | （xaml / dwm / hook / symbols / shell / runtime） |
| 设置契约 | `src/contracts/settings/<名称>.h` |
| 设置页 | `src/apps/settings/pages/<名称>/` |
