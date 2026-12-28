"""从发布提交、固定版本的端口和本次构建使用的投影头文件生成对应源码包。"""

import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile

from third_party_notices import COMPONENTS, ROOT


def add_tree(archive, directory, prefix):
    if not directory.is_dir():
        raise FileNotFoundError(directory)
    for path in sorted(directory.rglob("*")):
        if path.is_file():
            archive.write(path, prefix / path.relative_to(directory))


def add_upstream(archive, name, port, temp):
    # 只接受当前已审计的固定源码，端口更改下载方式或摘要时须重新核对。
    recipe = (port / "portfile.cmake").read_text(encoding="utf-8")
    repo = re.search(r"\bREPO\s+([\w.-]+/[\w.-]+)", recipe)[1]
    ref = re.search(r'\bREF\s+"?([^"\s]+)', recipe)[1].replace("${VERSION}", COMPONENTS[name][0].split("#")[0])
    checksum = re.search(r"\bSHA512\s+([0-9a-f]{128})\b", recipe)[1]
    url = f"https://codeload.github.com/{repo}/tar.gz/{ref}"
    path = temp / f"{name}.tar.gz"
    subprocess.run(["curl", "-fsSL", "--retry", "3", "-o", path, url], check=True)
    if hashlib.sha512(path.read_bytes()).hexdigest() != checksum:
        raise ValueError(f"SHA512 mismatch: {url}")
    archive.write(path, f"dependencies/{path.name}", compress_type=ZIP_STORED)


def main():
    config = json.loads((ROOT / "vcpkg-configuration.json").read_text(encoding="utf-8"))
    baseline = config["default-registry"]["baseline"]
    registry = ROOT / "build/registry"
    if subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=registry, text=True).strip() != baseline:
        raise ValueError("Unexpected vcpkg baseline")
    commit = os.environ["GITHUB_SHA"]
    output = ROOT / "build/source.zip"
    subprocess.run(["git", "archive", "--format=zip", "-o", output, commit], cwd=ROOT, check=True)
    with TemporaryDirectory() as temp, ZipFile(output, "a", compression=ZIP_DEFLATED) as archive:
        archive.writestr("BUILD.json", json.dumps({
            "commit": commit,
            "build": int(os.environ["GITHUB_RUN_NUMBER"]),
            "windows_sdk": os.environ["WindowsSDKVersion"],
            "msvc": os.environ["VCToolsVersion"],
            "vcpkg_baseline": baseline,
            "dependencies": {name: spec[0] for name, spec in COMPONENTS.items()},
        }, indent=2))
        ports = registry / "ports"
        archive.write(registry / "LICENSE.txt", "dependencies/vcpkg/LICENSE.txt")
        for name in [*COMPONENTS, "vcpkg-cmake", "vcpkg-cmake-config"]:
            port = ports / name
            if name == "detours":
                # 本地覆盖端口和修改补丁已在 git archive 内。
                port = ROOT / "src/engine/hook/src/ports/detours"
            else:
                add_tree(archive, port, Path("dependencies/vcpkg/ports") / name)
            if name in COMPONENTS and name != "cppwinrt":
                add_upstream(archive, name, port, Path(temp))
        # C++/WinRT 通过 SDK 元数据生成头文件，生成工具版本与输入记录在端口和 BUILD.json。
        headers = ROOT / "build/x64-release/vcpkg_installed/x64-windows-static/include/winrt"
        add_tree(archive, headers, Path("dependencies/include/winrt"))
        for file in ("dependencies/include/winrt/base.h", "src/engine/hook/src/ports/detours/defer-release.patch",
                     ".github/workflows/release.yml", "installer/wix/build.ps1", "scripts/release/package.ps1"):
            if not archive.getinfo(file).file_size:
                raise ValueError(f"Empty source: {file}")


if __name__ == "__main__":
    main()
