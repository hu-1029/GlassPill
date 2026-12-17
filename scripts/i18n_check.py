#!/usr/bin/env python3
"""GlassPill 多语言词条一致性检查脚本。

校验 resources/i18n/zh-CN.json 与 en-US.json：
1. 文件存在且为无 BOM 的合法 UTF-8 JSON；
2. 根节点为扁平对象，无重复键，所有值均为非空字符串；
3. 键名符合 "<区域>.<页面>.<条目>" 规范（至少 3 段小写标识符）；
4. 中英两份词条的键集合完全一致；
5. 共享键中的命名/位置占位符（如 {feature}）集合一致。
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
from pathlib import Path
import re
import sys
from typing import Any

REQUIRED_LOCALES = ("zh-CN", "en-US")
KEY_FORMAT_RE = re.compile(r"^[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*){2,}$")
PLACEHOLDER_RE = re.compile(r"\{([a-zA-Z0-9_]+)\}")


@dataclass(frozen=True)
class Issue:
    file: str
    code: str
    message: str

    def format(self) -> str:
        return f"{self.file} [{self.code}] {self.message}"


@dataclass(frozen=True)
class CheckResult:
    issues: list[Issue]
    key_counts: dict[str, int]


def _extract_placeholders(text: str) -> set[str]:
    # 先移除转义的双大括号 {{ 和 }}，再提取真实占位符名称
    unescaped = text.replace("{{", "").replace("}}", "")
    return set(PLACEHOLDER_RE.findall(unescaped))


def _load_flat_json(path: Path, issues: list[Issue]) -> dict[str, str] | None:
    rel_name = path.name
    if not path.is_file():
        issues.append(Issue(rel_name, "MISSING_FILE", f"找不到语言资源文件: {path}"))
        return None

    try:
        raw_bytes = path.read_bytes()
    except OSError as exc:
        issues.append(Issue(rel_name, "READ_ERROR", f"无法读取文件: {exc}"))
        return None

    if raw_bytes.startswith(b"\xef\xbb\xbf"):
        issues.append(Issue(rel_name, "UTF8_BOM", "禁止使用 UTF-8 BOM，请保存为无 BOM 的 UTF-8"))
        raw_bytes = raw_bytes[3:]

    try:
        text = raw_bytes.decode("utf-8")
    except UnicodeDecodeError as exc:
        issues.append(Issue(rel_name, "INVALID_UTF8", f"文件不是有效的 UTF-8 编码: {exc}"))
        return None

    duplicates: list[str] = []

    def _detect_duplicates(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
        obj: dict[str, Any] = {}
        for key, value in pairs:
            if key in obj:
                duplicates.append(key)
            obj[key] = value
        return obj

    try:
        data = json.loads(text, object_pairs_hook=_detect_duplicates)
    except json.JSONDecodeError as exc:
        issues.append(Issue(rel_name, "INVALID_JSON", f"JSON 语法错误（第 {exc.lineno} 行第 {exc.colno} 列）: {exc.msg}"))
        return None

    for dup_key in duplicates:
        issues.append(Issue(rel_name, "DUPLICATE_KEY", f"存在重复键: '{dup_key}'"))

    if not isinstance(data, dict):
        issues.append(Issue(rel_name, "NOT_OBJECT", "JSON 根节点必须为扁平对象 (object)"))
        return None

    entries: dict[str, str] = {}
    for key, value in data.items():
        if not isinstance(key, str) or not KEY_FORMAT_RE.match(key):
            issues.append(
                Issue(
                    rel_name,
                    "INVALID_KEY_FORMAT",
                    f"键名 '{key}' 不符合 '<区域>.<页面>.<条目>' 小写点分规范",
                )
            )

        if not isinstance(value, str):
            issues.append(
                Issue(
                    rel_name,
                    "NON_STRING_VALUE",
                    f"键 '{key}' 的值必须为字符串（当前类型为 {type(value).__name__}），禁止嵌套结构",
                )
            )
            continue

        if value.strip() == "":
            issues.append(Issue(rel_name, "EMPTY_VALUE", f"键 '{key}' 的翻译文本不能为空"))

        entries[key] = value

    return entries


def check_i18n_directory(i18n_dir: Path) -> CheckResult:
    issues: list[Issue] = []
    loaded: dict[str, dict[str, str]] = {}
    key_counts: dict[str, int] = {}

    for locale in REQUIRED_LOCALES:
        file_path = i18n_dir / f"{locale}.json"
        parsed = _load_flat_json(file_path, issues)
        if parsed is not None:
            loaded[locale] = parsed
            key_counts[locale] = len(parsed)

    if len(loaded) == len(REQUIRED_LOCALES):
        zh_keys = set(loaded["zh-CN"].keys())
        en_keys = set(loaded["en-US"].keys())

        missing_in_en = sorted(zh_keys - en_keys)
        for key in missing_in_en:
            issues.append(Issue("en-US.json", "MISSING_KEY", f"缺少 zh-CN.json 中定义的键: '{key}'"))

        missing_in_zh = sorted(en_keys - zh_keys)
        for key in missing_in_zh:
            issues.append(Issue("zh-CN.json", "MISSING_KEY", f"缺少 en-US.json 中定义的键: '{key}'"))

        for key in sorted(zh_keys & en_keys):
            zh_ph = _extract_placeholders(loaded["zh-CN"][key])
            en_ph = _extract_placeholders(loaded["en-US"][key])
            if zh_ph != en_ph:
                issues.append(
                    Issue(
                        "zh-CN.json/en-US.json",
                        "PLACEHOLDER_MISMATCH",
                        f"键 '{key}' 的占位符不一致: zh-CN={sorted(zh_ph)} vs en-US={sorted(en_ph)}",
                    )
                )

    return CheckResult(issues=issues, key_counts=key_counts)


def main(argv: list[str] | None = None) -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")

    default_dir = Path(__file__).resolve().parents[1] / "resources" / "i18n"

    parser = argparse.ArgumentParser(description="GlassPill 中英双语 JSON 资源一致性检查工具")
    parser.add_argument(
        "--dir",
        type=Path,
        default=default_dir,
        help="多语言 JSON 目录路径（默认 resources/i18n）",
    )
    args = parser.parse_args(argv)

    result = check_i18n_directory(args.dir)
    for issue in result.issues:
        print(issue.format())

    if result.issues:
        print(f"[i18n_check] FAILED: 发现 {len(result.issues)} 处多语言资源问题。")
        return 1

    zh_count = result.key_counts.get("zh-CN", 0)
    en_count = result.key_counts.get("en-US", 0)
    print(f"[i18n_check] OK: 中英词条完全一致（zh-CN={zh_count} 条，en-US={en_count} 条）。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
