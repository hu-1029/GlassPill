"""演练与正式草稿共用同一份附件清单和中文发布页。"""

import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess


def public_files(directory, version, status):
    suffix = "-unsigned" if status == "unsigned" else ""
    names = [f"GlassPill-{version}-{arch}{suffix}.msi" for arch in ("x64", "arm64")]
    names.append(f"GlassPill-{version}-source.zip")
    manifest = directory / "SHA256SUMS.txt"
    if {p.name for p in directory.iterdir()} != {*names, manifest.name}:
        raise ValueError("Expected exactly two installers, corresponding source and SHA256SUMS.txt")
    expected = []
    for name in names:
        path = directory / name
        if not path.is_file() or not path.stat().st_size:
            raise ValueError(f"Missing or empty asset: {name}")
        with path.open("rb") as stream:
            digest = hashlib.file_digest(stream, "sha256").hexdigest()
        expected.append(f"{digest}  {name}")
    if sorted(manifest.read_text(encoding="utf-8").splitlines()) != sorted(expected):
        raise ValueError("SHA256SUMS.txt does not match the three public files")
    return [*names, manifest.name]


def render(notes, tag, version, status, files, repo, commit, run_id):
    x64, arm64, source, sums = files
    download = f"{repo}/releases/download/{tag}"
    tree = f"{repo}/tree/{commit}"
    blob = f"{repo}/blob/{commit}"
    unsigned = status == "unsigned"
    signature = "未签名" if unsigned else "已签名"
    notice = "本版未签名，安装时 Windows 可能提示“未知发布者”。" if unsigned else "本版已签名，请检查数字签名和发布者。"

    # 各版本只维护功能和说明文字，下载地址、签名提示及构建信息由流水线填入。
    body = re.sub(r"^# [^\n]+\n", "", notes.strip()).strip()
    features, _, rest = body.partition("\n## 支持的系统\n")
    systems, _, rest = rest.partition("\n## 安装和升级\n")
    details, _, license_text = rest.partition("\n## 许可证与源码\n")
    if not all(s.strip() for s in (features, systems, details)) or "GPL-3.0-only" not in license_text:
        raise ValueError("Check release notes headings and license against docs/releases/v1.0.0.md")
    return f"""## 下载 GlassPill {tag}

**[⬇ 下载 x64 安装包]({download}/{x64})**　适用于绝大多数电脑（英特尔、AMD）

**[⬇ 下载 ARM64 安装包]({download}/{arm64})**　适用于搭载骁龙等 ARM64 处理器的电脑

{systems.strip()}

> {notice}请核对 [SHA-256 校验清单]({download}/{sums})，摘要不一致时请勿安装。

{features.strip()}

<details>
<summary>安装、升级、卸载与已知注意事项</summary>

## 安装和升级

{details.strip()}

</details>

## 开源许可

{license_text.strip()}

[下载完整对应源码]({download}/{source})，包含项目源码、依赖源码与补丁、构建配置和安装脚本。

<details>
<summary>构建信息、依赖与隐私说明</summary>

- 版本 {version}（{signature}），[构建记录]({repo}/actions/runs/{run_id})
- [构建提交 {commit}]({repo}/commit/{commit})
- 构建号与依赖版本见源码包内的 BUILD.json。
- [依赖清单]({blob}/vcpkg.json) · [版本基线]({blob}/vcpkg-configuration.json) · [依赖审计]({blob}/docs/releases/license-audit.md)
- [构建流程]({blob}/.github/workflows/release.yml) · [打包脚本]({blob}/scripts/release/package.ps1) · [安装脚本]({tree}/installer/wix) · [隐私说明]({blob}/docs/releases/PRIVACY.md)

</details>
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--draft", action="store_true")
    args = parser.parse_args()
    tag, status = os.environ["TAG"], os.environ["STATUS"]
    if not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag) or status not in ("unsigned", "signed"):
        raise ValueError("Invalid tag or signing status")
    version = f"{tag[1:]}.{os.environ['GITHUB_RUN_NUMBER']}"
    repo = f"{os.environ['GITHUB_SERVER_URL']}/{os.environ['GITHUB_REPOSITORY']}"
    commit = os.environ["GITHUB_SHA"]
    files = public_files(args.directory, version, status)
    notes = Path(f"docs/releases/{tag}.md").read_text(encoding="utf-8")
    page = render(notes, tag, version, status, files, repo, commit, os.environ["GITHUB_RUN_ID"])
    with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
        summary.write(page)
    if args.draft:
        signature = "未签名" if status == "unsigned" else "已签名"
        subprocess.run([
            "gh", "release", "create", tag, "--draft", "--target", commit,
            "--title", f"GlassPill {tag}（{signature}）", "--notes-file", "-",
            *(args.directory / name for name in files),
        ], input=page.encode("utf-8"), check=True)


if __name__ == "__main__":
    main()
