# GlassPill 安全厂商误报复核与白名单申请

本指南供发布维护者使用。厂商会自行判断是否调整检测或授予认证。无需用户关闭防护、排除安装目录或信任整个 Explorer 进程。

## 先核对告警和样本

1. 记录安全产品、引擎与病毒库版本、Windows 版本和架构、时间及时区、告警原文与检测名、触发步骤（下载、安装、登录、打开设置或升级）。区分文件查杀、运行时行为拦截、下载网址被拦和应用信誉提示。保留已脱敏的截图或检测报告。
2. 对照[签名指南](signing-guide.md)、构建提交、Actions 运行号、签名状态及发布清单。目录中若有多个版本的加载器，按告警指向的实际文件取样。安装后的 `GlassLoader.<四段版本>.dll` 对应构建中的 `GlassLoader.dll`。安装操作和嵌入式界面还使用 `GlassPillInstallerActions.dll`。仅当 MSI 自身被报时才优先提交 MSI。
3. 使用最终分发的原始字节。签名会改变哈希，不能拿签名前的 CI 文件替代已签名样本。`SHA256SUMS.txt` 列出 MSI 和符号包，内部文件另算哈希。来自不明来源、签名不符或无法对应构建的样本应暂停分发并排查，不能直接定性为误报。

```powershell
$file = Read-Host '输入告警文件的完整路径'
Get-FileHash -Algorithm SHA256 -LiteralPath $file
Get-AuthenticodeSignature -LiteralPath $file | Select-Object Status, SignerCertificate
(Get-Item -LiteralPath $file).VersionInfo | Select-Object FileVersion, OriginalFilename
```

### 复核构建报告

在 Build 或 Release 的每个架构下查找 `[av] PASS`。要在同一构建环境复查，可在已启用 MSVC 和 Windows SDK 的 PowerShell 7 中运行下列命令。保留该次构建的 `GITHUB_RUN_NUMBER`，本地未设时按 0 校验。

```powershell
./scripts/release/av-hygiene-check.ps1 -BinDir build/x64-release/bin
```

脚本递归审查 bin 内全部 EXE 和 DLL，检查具名导入、版本资源、重算的 PE 校验和、Guard CF、动态基址、内嵌清单、节布局、CodeView 文件名及开发路径。导入表无法证明运行时没有动态解析 API。节和入口点检查能发现 UPX 等常见异常，无法证明任意未知壳都不存在。独立 PDB 仍需单独审查，申诉时不要附上符号包、密钥或未脱敏的诊断包。

## Microsoft Defender 和 SmartScreen

- **文件误报**。登录 [Microsoft Security Intelligence 文件提交页（WDSI）](https://www.microsoft.com/en-us/wdsi/filesubmission)，选择 **Software developer**，按实际告警选择 Microsoft Defender Antivirus 或 Microsoft Defender Smartscreen。对恶意软件误报选择 **Incorrectly detected as malware/malicious**，对不需要的应用误报选择 **Incorrectly detected as PUA**。填写真实检测名、定义版本和下方英文说明。每次只附相关文件。
- **发布前核验**。用相同开发者入口核验已定版、获准共享的候选文件。若界面没有适用的无告警选项，保留内部验证结果，不虚填检测名。仅有“无法识别的应用”提示时，先核对发布者、签名和下载来源。[微软的 SmartScreen 信誉说明](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/smartscreen-reputation)明确指出，消费端没有人工预授信誉的渠道。企业管理员可按组织政策提交复核。
- **追踪**。在提交历史保存编号和最终判定。仍有异议时通过结果页的开发者联系表补充复现证据，参见[微软提交说明](https://learn.microsoft.com/en-us/defender-xdr/submission-guide)。

## 其他厂商入口

| 厂商 | 操作与补充材料 |
| --- | --- |
| 火绒 | 从[火绒官网](https://www.huorong.cn/)的“病毒反馈”进入[反馈版块](https://bbs.huorong.cn/forum-44-1.html)。按置顶要求标为误报，写明命中模块、病毒库日期和隔离记录。 |
| 腾讯电脑管家 | 从[官网](https://guanjia.qq.com/)的“电脑软件误报申诉”进入[软件拦截标准](https://guanjia.qq.com/online_server/lj/)，选择“可疑文件申诉”。入口失效时走官网反馈中心。说明拦截发生在安装还是运行阶段，网址问题单独走网站拦截申诉。 |
| 360 | 按[官方答疑](https://bbs.360.cn/thread-16152401-1-1.html)选择[开发者认证和误报提交](https://open.soft.360.cn/regist.php)，填写对应主体及软件资料。个人用户可用[Windows 文件反馈](https://open.soft.360.cn/report.php)。 |
| Kaspersky | 在 [OpenTip](https://opentip.kaspersky.com/) 查哈希。已在沙箱分析的对象打开报告，选择 **Submit to reanalyze**，填写邮箱与说明。无报告时先确认可共享再送检。见[复核说明](https://opentip.kaspersky.com/Help/Doc_data/en-US/all-in-one.htm?sectionUrl=DynamicAnalysisDetectsHash.htm)。 |
| Bitdefender | 打开 [Sample or URL Submit](https://www.bitdefender.com/en-us/business/submit)，选实际产品、**False Positive** 和文件或网址类型，附命中模块及截图。见[样本提交说明](https://www.bitdefender.com/business/support/en/77211-343057-submitting-sample-files-and-websites-for-analysis.html)。 |
| Malwarebytes | 先读 [File Detections](https://forums.malwarebytes.com/forum/42-file-detections/) 置顶规则，再按要求提供桌面端检测报告和样本。仅第三方扫描站命中时按该版置顶专题处理，注明未在桌面端复现。 |

入口可能要求登录或开发者认证。论坛帖子和部分沙箱报告可能公开，未发布文件或含个人信息的材料只通过获准的私密渠道提供。不要在公开帖子中留下私人联系方式。

## 可复制的申诉模板

方括号替换为本次事实。按触发场景删减，签名状态可如实填“未签名”。若是行为拦截，补充触发该行为的进程和复现顺序。

### 中文文件复核

```text
主题：GlassPill [版本 / 架构] 文件误报复核申请 [检测名]

您好，我是 GlassPill 的维护者。[产品和版本 / 病毒库] 于 [时间和时区] 在
[Windows 版本] 执行 [步骤] 时，对 [文件名] 报告 [告警原文和处置]。
SHA-256：[哈希]    签名：[状态和发布者]
发布下载：[链接]    对应源码：https://github.com/hu-1029/GlassPill/commit/[提交]
复现与影响：[步骤、频率、影响]    附件：[脱敏报告和样本说明]

GlassPill 是 Windows 11 任务栏外观工具。安装包注册 COM ShellServiceObjects，
使 Explorer 加载 GlassLoader。宿主在需要时使用 InitializeXamlDiagnosticsEx。
加载器在 Explorer 内跟踪 XAML 元素并使用进程内钩子调整任务栏外观。
请复核上述具体文件和行为。若确认误报，请更正检测并告知复测方式。
若有适用的软件认证渠道，请告知申请条件。谢谢。
```

### WDSI 和海外厂商

```text
Subject: GlassPill [version, architecture] — [false positive review / pre-release validation]

I maintain GlassPill, an open-source Windows 11 taskbar customization tool.
File: [name]   SHA-256: [hash]   Authenticode: [status and publisher]
Source: https://github.com/hu-1029/GlassPill/commit/[commit]
Distribution: [official URL or authorized pre-release sample]

The installer registers a COM ShellServiceObject to load GlassLoader in Explorer.
The host can also request loading through InitializeXamlDiagnosticsEx.
The loader observes XAML elements and uses in-process hooks to style the taskbar.

[Detection] On [OS/build], [product/definitions] reported [exact detection or
warning] at [time, zone] during [steps]. Impact: [details]. Evidence: [report].
Please review this specific sample and advise how to verify the outcome.

[Pre-release only] No detection has been observed. We are submitting this
release candidate for classification if your program supports pre-release review.
```

发送前只保留适用的段落。按厂商、架构和哈希记录工单号、提交日期、判定及复测结果。更新病毒库后在隔离的 Windows 11 环境用同一哈希和原步骤复验。若仍命中，在原工单补充新报告。新版本或重新签名后重新核对哈希。
