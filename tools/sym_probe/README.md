# sym_probe 符号探测工具

从 GitHub Actions 的 `GlassPill-x64-release` 或 `GlassPill-arm64-release` 构建产物中解压 `sym_probe.exe`。在它所在的目录打开 PowerShell。工具只读映射目标 PE，不执行 DLL 的入口函数。只对可信模块和 PDB 做校准。

## 五个命令

```text
sym_probe.exe info <dll路径>
sym_probe.exe resolve <dll路径> <符号1> [符号2 ...] [--decorated] [--store <目录>]
sym_probe.exe search <dll路径> <关键词> [--store <目录>]
sym_probe.exe pattern <dll路径> "<特征码>"
sym_probe.exe cache <缓存文件> [--module <关键词>]
```

每个命令都支持 `--json`。文本中的 RVA 为相对映像基址的十六进制偏移，JSON 以整数保存。标准输出使用 UTF-8，错误写入标准错误。运行 `sym_probe.exe --help` 可查看参数。

| 命令 | 行为与 JSON 输出 |
|---|---|
| `info` | 离线读取模块身份，返回含 `machine`、`timeDateStamp`、`sizeOfImage`、`pdbName`、`guid`、`age`、`cacheKey`、`url` 的对象。没有 RSDS 时 PDB 名和 URL 为空，GUID 和 Age 为零。 |
| `resolve` | 按输入顺序精确查询，返回由 `symbol`、`rva` 组成的数组。默认按未修饰名查找，加 `--decorated` 后所有参数都按公共表的修饰名查找。未命中输出 `NOT FOUND`，JSON 里对应的 RVA 为 `null`。 |
| `search` | 区分大小写，在两种名称中找包含关键词的符号，返回 `decorated`、`undecorated`、`rva`。没有独立修饰名时两列相同。公开 PDB 可能不含私有函数。 |
| `pattern` | 离线扫描所有可执行节。字节用空格分隔，`?` 或 `??` 匹配任意一个字节。返回全部命中 RVA 的数组。 |
| `cache` | 只读校验并列出 GPSYMCACHE 1 缓存，返回 `cacheKey`、`symbol`、`rva`。负缓存显示为 `NOT FOUND` 或 `null`。`--module` 只匹配模块文件名，忽略大小写。校验失败会报错。 |

`resolve` 和 `search` 默认复用 `%LOCALAPPDATA%\GlassPill\symbols`。可用 `--store` 指定其他根目录，目录结构为 `<目录>\<PDB名>\<GUID和Age>\<PDB名>`，中间一层取自 `info` 的 cacheKey 最后一段。缺少有效文件时会访问微软符号服务器。自建 DLL 可先按此结构放入匹配的 PDB。工具不会改写宿主的偏移缓存。

退出码为 `0` 表示查询完成（含搜索、扫描或筛选结果为空），`1` 表示文件、格式、下载或解析等错误，`2` 表示命令行参数错误，`3` 表示 `resolve` 中至少一个符号未命中，其余结果仍会输出。

## 校准示例

1. 先记录模块身份，再搜索候选名称并精确解析。校准 C++ 重载时，从搜索结果复制修饰名，用单引号保护其中的特殊字符。

   ```powershell
   $dll = "$env:windir\System32\kernel32.dll"
   $store = Join-Path $env:LOCALAPPDATA 'GlassPill\symbols'
   .\sym_probe.exe info $dll
   .\sym_probe.exe search $dll CreateFile --store $store
   .\sym_probe.exe resolve $dll CreateFileW CreateFileA --store $store
   # 自建测试模块示例，需预置与 DLL 匹配的 PDB
   .\sym_probe.exe resolve .\gp_symbol_target.dll '?MultiplyAndBias@SampleCalculator@test_fixture@gp@@QEBAHH@Z' --decorated --store $store
   ```

2. 检查特征码是否唯一命中，并与目标模块相同版本的符号 RVA 交叉核对。下面的特征码来自测试 DLL。多处命中时应重新选择特征码。按模块名查缓存时也要对照完整的 cacheKey，防止混用不同架构或版本的数据。

   ```powershell
   .\sym_probe.exe pattern .\gp_symbol_target.dll 'B8 47 50 53 59 C3 ?? 37 42 89 AB CD EF 5A A5 7E'
   .\sym_probe.exe cache "$env:LOCALAPPDATA\GlassPill\cache\symbols-v1.cache" --module kernel32
   ```

3. 在仓库根目录保存同一版本的身份和解析结果。以下示例在 cmd.exe 中运行，直接将 UTF-8 字节写入文件，避免 Windows PowerShell 5.1 的重定向转码。按实际情况替换工具路径和文件名中的系统版本。

   ```bat
   set "PROBE=build\x64-release\bin\sym_probe.exe"
   "%PROBE%" info "%windir%\System32\kernel32.dll" --json > docs\research\kernel32-26100-x64-info.json
   "%PROBE%" resolve "%windir%\System32\kernel32.dll" CreateFileW --json > docs\research\kernel32-26100-x64-resolve.json
   ```
