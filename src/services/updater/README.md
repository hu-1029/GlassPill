# GlassPill 更新服务

手动和后台检查共用 CheckStable，访问固定的 [GitHub Releases API](https://api.github.com/repos/hu-1029/GlassPill/releases/latest)。只认三段正式标签。旧标签与当前标签无需升级。发现更高版本时，读取正文唯一的 GlassPill-Update-v1 注释，按冒号分隔的两段十六进制分别为 UTF-8 清单字节和 P-256 ECDSA/SHA-256 签名（64 字节 P1363 格式）。用内置公钥验证原始字节，再按本地架构核对标签、四段版本、固定仓库下载地址、附件名、长度及可用的 GitHub 摘要。只显示签名内的双语说明。详见[签署流程](../../../docs/releases/signing-guide.md)。

UpdateSession 将 Download 与 Install 分开。下载前重新检查签名、当前版本、架构和包信息，下载后核对长度与 SHA-256。只有用户确认才重新验签和锁定文件复算摘要，交给交互式 Windows Installer。若另设 GP_UPDATE_PUBLISHER，必须同时满足 Authenticode 发布者验证。关闭设置会丢弃待安装文件。旧版通用 CheckAsync 仍支持下列清单格式，单独使用无独立签名的旧清单必须提供受信发布者。

## 静态清单

稳定版用以下 UTF-8 JSON 结构，打包时固定实际的 GitHub Release 下载地址。下例仅示意字段，发布时按每个最终签名 MSI 的实际字节数和 SHA-256 填写。

```json
{
  "schemaVersion": 1,
  "channel": "stable",
  "latestVersion": "1.0.1.0",
  "minOsBuild": 22621,
  "releaseDate": "2026-12-27",
  "releaseNotesZh": "修复启动问题",
  "releaseNotesEn": "Fix a startup issue",
  "packages": {
    "x64": {
      "url": "https://example.org/GlassPill-1.0.1.0-x64.msi",
      "sha256": "0000000000000000000000000000000000000000000000000000000000000000",
      "sizeBytes": 1234567,
      "mandatory": false
    },
    "arm64": {
      "url": "https://example.org/GlassPill-1.0.1.0-arm64.msi",
      "sha256": "1111111111111111111111111111111111111111111111111111111111111111",
      "sizeBytes": 1234568,
      "mandatory": false
    }
  }
}
```

- 清单上限 1 MiB，单包上限 1 GiB。至少提供一种支持的架构。未知字段会忽略，重复键会被拒绝。
- `CheckAsync` 接受 HTTPS 地址、当前四段文件版本和渠道（`stable` 或 `beta`）。渠道不符返回错误。没有更高版本、系统 Build 不足或缺少原生架构安装包时返回成功的空值。
- 两个 Async 方法都在调用线程等待异步 WinHTTP 操作，接受 `std::stop_token`。进度回调在调用线程接收已写入和预期总字节数。系统验签期间的取消在验签返回后生效。
- `DownloadAndVerifyAsync` 仅在文件校验与相应信任策略全部通过后返回本地路径。在同一实例串行调用 `LaunchInstaller`，它只接受最近验证成功的路径，会重新校验并启动系统 msiexec。静默参数默认为关闭。安装成功与否由 Windows Installer 决定。
