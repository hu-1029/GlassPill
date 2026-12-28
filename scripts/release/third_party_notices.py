"""使用本次构建实际安装的 vcpkg 许可文本生成声明，默认不访问网络。"""

import argparse
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUTPUT = ROOT / "THIRD_PARTY_NOTICES.txt"

# 更新依赖时同时复核上游版权、项目补丁、分发范围和许可兼容性。
COMPONENTS = {
    "wil": ("1.0.260126.7", "Windows Implementation Libraries (WIL)", "MIT",
            "https://github.com/microsoft/wil/tree/v1.0.260126.7",
            "Header-only Windows support library."),
    "detours": ("2025-06-20#2", "Microsoft Detours", "MIT",
                "https://github.com/microsoft/Detours/tree/9764cebcb1a75940e68fa83d6730ffaf0f669401",
                "Statically linked into GlassLoader. Modified by GlassPill for thread\n"
                "preflight, atomic publication and deferred reclamation. See\n"
                "src/engine/hook/src/ports/detours/defer-release.patch in the source."),
    "cppwinrt": ("3.0.260818.1#1", "Microsoft Windows C++/WinRT", "MIT",
                 "https://www.nuget.org/packages/Microsoft.Windows.CppWinRT/3.0.260818.1",
                 "Generated projection headers. The generator is a build tool."),
    "nlohmann-json": ("3.12.0#2", "JSON for Modern C++ (nlohmann/json)", "MIT",
                      "https://github.com/nlohmann/json/tree/v3.12.0",
                      "Header-only library. Additional MIT copyright notices in the headers:\n"
                      "Copyright (c) 2008-2009 Björn Hoehrmann <bjoern@hoehrmann.de>\n"
                      "Copyright (c) 2009 Florian Loitsch <https://florian.loitsch.com/>\n"
                      "Copyright (c) 2016-2021 Evan Nemerson <evan@nemerson.com>\n"
                      "Copyright (c) 2018 The Abseil Authors"),
    "gtest": ("1.18.0", "GoogleTest", "BSD-3-Clause",
              "https://github.com/google/googletest/tree/v1.18.0",
              "Tests only. No GoogleTest code is linked into the installed applications\n"
              "or MSI custom actions. This notice also covers separate test binaries."),
}


def installed_versions(path, triplet):
    versions = {}
    # 首次配置后新增包可能仍在 vcpkg 的增量记录中，按写入顺序重放。
    files = [path] if path.is_file() else []
    files.extend(sorted((path.parent / "updates").glob("[0-9]*")))
    paragraphs = (block for file in files for block in file.read_text(encoding="utf-8").split("\n\n"))
    for paragraph in paragraphs:
        fields = dict(line.split(": ", 1) for line in paragraph.splitlines()
                      if not line.startswith(" ") and ": " in line)
        if fields.get("Architecture") != triplet or fields.get("Feature"):
            continue
        if fields.get("Status") != "install ok installed":
            versions.pop(fields["Package"], None)
            continue
        revision = fields.get("Port-Version", "0")
        versions[fields["Package"]] = fields["Version"] + (f"#{revision}" if revision != "0" else "")
    return versions


def render(share):
    sections = ["GlassPill | Third-party notices\n\nGlassPill is licensed under GPL-3.0-only (see LICENSE).\n"
                "Third-party code retains the following notices and licenses.\n"
                "A # suffix identifies a vcpkg port revision."]
    for port, (version, title, license_id, url, usage) in COMPONENTS.items():
        text = (share / port / "copyright").read_text(encoding="utf-8-sig")
        if "Copyright" not in text or "WARRANTIES" not in text:
            raise ValueError(f"Incomplete copyright for {port}")
        text = "\n".join(line.rstrip() for line in text.splitlines()).strip("\n")
        sections.append(f"{title} {version} | {license_id}\n{url}\n{usage}\n\n{text}")
    return ("\n\n" + "-" * 72 + "\n\n").join(sections) + "\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("prefix", type=Path, help="例如 build/x64-release/vcpkg_installed/x64-windows-static")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    actual = installed_versions(args.prefix.parent / "vcpkg/status", args.prefix.name)
    expected = {port: spec[0] for port, spec in COMPONENTS.items()}
    if actual != expected:
        raise SystemExit(f"Review target dependencies: {actual} != {expected}")
    notices = render(args.prefix / "share")
    if args.check:
        if OUTPUT.read_text(encoding="utf-8") != notices:
            raise SystemExit("THIRD_PARTY_NOTICES.txt differs from installed licenses")
        print("Verified third-party notices:", actual)
    else:
        OUTPUT.write_bytes(notices.encode("utf-8"))
