# GlassPill 更新服务

在宿主或设置中心的工作线程使用 `gp::services::updater::UpdateService`。构造时传入本地受信配置中的签名证书使用者 CN。空名称不能下载，开发版与发布版都拒绝未签名包。没有正式签名时，S3 的 unsigned 产物只适合手动测试。

## 静态清单

按渠道分别提供 UTF-8 JSON。下例仅示意字段，发布时按每个最终签名 MSI 的实际字节数和 SHA-256 填写。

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
- `DownloadAndVerifyAsync` 仅在长度、SHA-256、签名链和发布者全部通过后返回本地路径。在同一实例串行调用 `LaunchInstaller`，它只接受最近验证成功的路径，会重新校验并启动系统 msiexec。静默参数默认为关闭。安装成功与否由 Windows Installer 决定。
