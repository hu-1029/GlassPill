# 测试

| 目录 | 内容 | 在哪里运行 |
|---|---|---|
| `unit/<层>/<模块>/` | 单元测试，按 src 的层级镜像组织 | GitHub Actions（每次推送） |
| `integration/` | 集成测试（真实注入 explorer） | Win11 真机或虚拟机（以后） |
| `fixtures/` | 测试数据：XAML 树样本、PE 文件片段、设置样本 | — |

测试只能通过公开头文件 `include/gp/...` 测试模块，不能访问 `src/` 私有实现。
