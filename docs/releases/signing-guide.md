# GlassPill 发布与代码签名

## 先演练，再发版

先在目标提交核对 `resources/version/version.json` 的 major、minor、patch。以下以 `1.0.0` 为例。标签用三段版本，文件、MSI 和附件名另加本次工作流的 `GITHUB_RUN_NUMBER`。不同工作流的运行编号独立，不能混用日常 Build 与 Release 的二进制、符号或安装包。

1. 在 Actions → Release → Run workflow 选择受信任的提交所在分支，输入 `1.0.0`，保留默认的 `dry_run=true`。演练强制使用 `none`，只上传 Actions 产物，不建标签或草稿。
2. [GitHub 要求手动入口先存在于默认分支](https://docs.github.com/en/actions/reference/workflows-and-actions/workflow-syntax#onworkflow_dispatch)。首次合并前可执行 `gh workflow run build.yml --ref <分支> -f release_dry_run=1.0.0`。此入口只读，调用该分支的同一个 release.yml，不传递签名凭据。
3. 在打包任务摘要预览发布页，检查顶部两个安装包链接，在检查任务摘要核对签名状态。按四段版本下载产物，例如 `GlassPill-v1.0.0.123`，解压后在 Git Bash 运行 `sha256sum --strict -c SHA256SUMS.txt`。清单只列 x64 和 ARM64 安装包及完整对应源码包。实机校准工具和调试符号不加入发布页。
4. 正式发布前限制可创建 `v*` 标签的人员并审查工作流变更。推送对应标签（如 `git push origin v1.0.0`）或关闭演练手动运行。手动运行时确认同名标签不存在或指向同一提交。仅最后的草稿任务有仓库内容写权限。核对草稿提交、附件、签名、校验和后再人工发布。已有同版本发布时先检查，流程不覆盖旧附件。

默认不配置证书。仓库 Settings → Secrets and variables → Actions 的 **Variables** 中 `GP_SIGN_MODE` 未设或为 `none` 时，跳过签名。发布标题统一为 `GlassPill v主.次.修订`，安装包统一为 `GlassPill-四段版本-架构.msi`。请以签名验证结果确认文件的实际签名状态。其他云端模式缺配置或签名、时间戳、验签失败都会中断。只在 **Secrets** 填写下文的云端参数，禁止把凭据写入 YAML、命令历史、日志或源码。正式对外发布前核对发布者和证书链。

## 调试符号归档

公开仓库的工作流产物可供有读取权限的登录用户下载。构建机用仓库变量 `GP_SYMBOL_RECIPIENT` 中的单个 ASCII 格式 OpenPGP 公钥加密每个架构的 PDB 和构建记录。仅上传密文与独立校验清单，发布构建缺公钥会中止，日常构建缺公钥时不上传符号。归档密钥独立于代码签名。私钥只保留在维护者机器上，务必离线备份，切换公钥后保留旧私钥。

发布流水线的加密归档保留 90 天。请在到期前在维护机运行下列命令，参数为发布工作流网址末尾的运行编号。脚本需要 GitHub CLI 和 GnuPG，从 `%LOCALAPPDATA%\GlassPill-ReleaseArchive\gnupg` 读取密钥，在同级的 `run-运行编号` 目录保存密文、摘要与解密后的 ZIP，校验提交、构建号和架构。不要把该目录提交到仓库。

```powershell
./scripts/release/save-symbols.ps1 -RunId <运行编号>
```

## 稳定版独立更新签名（自 1.0.2 起）

客户端通过 GitHub Releases 最新正式版接口检查更新。在公开前用维护机当前用户的 Windows CNG 密钥 GlassPill.Release.Update.P256.v1 签署更新声明。密钥只用于更新，禁止导出或提交私钥。切换机器前应先用原密钥签发包含新公钥的过渡版。原密钥丢失后需手动下载安装新信任版本。

1. 核对草稿目标提交、构建检查、完整源码、安装包版本和架构，将四个公开附件下载到独立目录。核对每个附件的 API 摘要，复算 SHA256SUMS.txt。
2. 在对应提交根目录用 PowerShell 7.2 以上运行 `./scripts/release/sign-update.ps1 -Assets <附件目录> -Build <Release运行序号> -NotesZh <中文纯文本> -NotesEn <英文纯文本>`。把输出的一行 HTML 注释附在草稿正文末尾，只保留一份。改包、换版本或修改签名说明后必须重新核验并签署。
3. 重新读取草稿 API JSON。在同一目录保存原始 JSON，把 GP_TEST_RELEASE_JSON 设置为其绝对路径，运行对应构建的 gp_test_services_updater_integration.exe --gtest_filter=UpdaterReleaseIntegration.*。该用例只在内存模拟公开状态，核对两套安装包和篡改拒绝，不安装。公开后清空变量再测实际接口。
4. 未配置 GP_UPDATE_PUBLISHER 时仍强制独立签名。配置后还要求 Authenticode 证书链及发布者匹配。稳定版不再上传 manifest.json。独立签名不消除 Windows 对未知发布者的提示。

## 发布前核对许可证和源码

GlassPill 采用 [GPL-3.0-only](../../LICENSE)。在 Release 草稿中注明构建提交和构建号，并在二进制下载位置提供完整对应源码的下载链接，无需额外付费。核对源码包含该版本所需的构建和安装脚本、依赖信息及必要的依赖源码。检查 MSI 安装目录中的许可证与第三方声明。符号包仅供调试，不能替代源码。

## 选用云签名

在 Microsoft Entra 注册专用应用，创建有到期时间的客户端机密，将租户 ID、应用 ID 和机密**值**分别存入 `AZURE_TENANT_ID`、`AZURE_CLIENT_ID`、`AZURE_CLIENT_SECRET`。按需授权，定期轮换。两种模式共用这三项 Secrets。

| GP_SIGN_MODE | 配置与额外 Secrets |
| --- | --- |
| `azure-trusted-signing` | 在 Azure 创建 Artifact Signing（原 Trusted Signing）账户，完成身份验证并创建 Public Trust 证书配置文件。给应用分配该配置文件的 Artifact Signing Certificate Profile Signer 角色。将账户所在区域的完整 HTTPS 终结点、账户名和配置文件名分别存入 `GP_SIGN_ENDPOINT`、`GP_SIGN_ACCOUNT`、`GP_SIGN_PROFILE`。 |
| `cloud-kms` | 使用已有 Azure Key Vault 中带私钥签名能力的代码签名证书。授权应用读取证书和所需公钥信息、执行密钥签名。将保险库 HTTPS 地址和证书名称存入 `GP_KEY_VAULT_URL`、`GP_KEY_VAULT_CERTIFICATE`。 |

第一种使用 [Microsoft 客户端与 SignTool](https://learn.microsoft.com/azure/trusted-signing/how-to-signing-integrations)，工作流下载 x64 插件并设置 `GP_SIGN_DLIB`，元数据在临时目录生成，用完清除。第二种使用 [AzureSignTool](https://github.com/vcsjones/AzureSignTool/tree/v7.0.1) 的 `-kvm` 读取环境凭据。本地运行时需准备同样的工具和环境变量。两条路径最终均用 Windows SDK SignTool 验签。

## EV 硬件 Key 与本地补签

向受 Windows 信任的 CA 申请 EV 代码签名，先确认组织资质、验证材料、签名次数和交付形式，按 CA 要求完成企业和经办人核验。选 USB Key 时确认驱动支持 Windows CNG/CSP 和 SignTool。云托管方案则先确认 CA 支持拟用的密钥服务和证书签发流程。不要尝试从硬件导出私钥。

在隔离的签名机准备 Windows SDK、WiX 5.0.2 和 PowerShell 7。使用同一提交的干净工作区，下载演练中的 `x64-release` 与 `arm64-release` 中间产物，分别解压到 `build\x64-release\bin`、`build\arm64-release\bin`，确认来源和构建号。也可本地按两个 CMake 预设构建，构建前就设置相同的构建号。本地无编号构建用 0。

将同次演练的对应源码包复制为 `build/source.zip`，核对摘要和包内 `BUILD.json`。插入 Key，按 CA 说明安装中间件并让证书出现在当前用户的“个人”证书库。核对主体、有效期和代码签名用途，选中正确的证书指纹。以下在仓库根目录执行，示例构建号须换成实际值。

```powershell
Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert | Format-Table Subject, Thumbprint, NotAfter
$env:GP_SIGN_MODE = 'local-token'
$env:GP_SIGN_THUMBPRINT = Read-Host '输入证书指纹（40 位，无空格）'
$env:GITHUB_RUN_NUMBER = '123'
$env:DOTNET_ROLL_FORWARD = 'Major'
./scripts/release/package.ps1 -SourceArchive build/source.zip
```

按硬件提示输入 PIN。脚本原地签署每个架构的 GlassPill.exe、GlassPillSettings.exe、GlassLoader.dll、GlassPillInstallerActions.dll，逐个验签，再执行 WiX 构建、语言转换和 ICE 校验，最后签署并验证 MSI。只给旧 MSI 加签无法补签安装后加载的 DLL。完整结果在 `build/release/1.0.0.123/`。单架构可用 `-Architecture x64`，重试时用干净的输入和新输出目录。

如已有允许导出的测试证书，可在专用机将 `GP_SIGN_MODE` 改成 `pfx`，由本地机密管理器向进程注入 `GP_PFX_PATH` 和 `GP_PFX_PASSWORD`。PFX 存放在仓库外。SignTool 的 `/p` 会让密码出现在子进程命令行，避免在共享机器使用，结束后清空环境变量。两种本地模式均不用于托管 Runner。

## 时间戳与复核

本地补签不依赖 GitHub 在线签名，但 RFC 3161 时间戳和证书吊销检查仍需网络。文件与时间戳摘要均用 SHA-256，`/sha1` 仅按指纹定位证书。默认时间戳地址为 `http://timestamp.digicert.com`，Artifact Signing 使用 `http://timestamp.acs.microsoft.com`。确认代理、防火墙、系统时间与证书链正常，服务不可用时恢复网络后重做，勿取消时间戳。可在 SDK 命令行用 [SignTool](https://learn.microsoft.com/windows/win32/seccrypto/using-signtool-to-sign-a-file) 的 `signtool verify /pa /tw /v <文件>` 复核 MSI 和解压出的每个 EXE、DLL。任何补签或重新压缩都要重新生成 SHA256SUMS.txt。
