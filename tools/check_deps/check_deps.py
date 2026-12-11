#!/usr/bin/env python3
"""GlassPill 依赖铁律静态检查工具。

扫描 src/ 下的 C++ 源文件/头文件与各模块 CMakeLists.txt，
依据 rules.json 中的数据驱动规则自动校验 R1/R2/R3/R5/R8 及模块白名单。
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import fnmatch
import json
import posixpath
import re
import sys
from pathlib import Path
from typing import Any


SOURCE_EXTENSIONS = {".h", ".hpp", ".cpp", ".ipp"}

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')
GP_INCLUDE_RE = re.compile(r"^gp/([^/]+)/([^/]+)(?:/|$)")

CMAKE_GP_CALL_RE = re.compile(
    r"\b(gp_add_library|gp_add_executable|gp_add_shared_library)\s*\(",
    re.IGNORECASE,
)
CMAKE_KEYWORDS = {
    "NAME",
    "INTERFACE",
    "WIN32",
    "SOURCES",
    "PUBLIC_DEPS",
    "PRIVATE_DEPS",
    "DEPS",
    "DEF_FILE",
    "OUTPUT_NAME",
    "VERSION_DESCRIPTION",
    "LABELS",
}
CMAKE_DEP_KEYWORDS = {"PUBLIC_DEPS", "PRIVATE_DEPS", "DEPS"}


@dataclass(frozen=True)
class Violation:
    file: str
    line: int
    rule: str
    message: str

    def format(self) -> str:
        return f"{self.file}:{self.line} {self.rule} {self.message}"


@dataclass(frozen=True)
class CheckResult:
    violations: list[Violation]
    scanned_sources: int
    scanned_cmake: int


def load_rules(rules_path: Path) -> dict[str, Any]:
    with rules_path.open("r", encoding="utf-8") as fh:
        return json.load(fh)


def _to_posix(path: Path, root: Path) -> str:
    return path.relative_to(root).as_posix()


def _is_exempt(rel_posix: str, exempt_patterns: list[str]) -> bool:
    for pattern in exempt_patterns:
        norm_pat = pattern.replace("\\", "/")
        if norm_pat.endswith("/**"):
            prefix = norm_pat[:-3].rstrip("/")
            if rel_posix == prefix or rel_posix.startswith(prefix + "/"):
                return True
        if fnmatch.fnmatch(rel_posix, norm_pat):
            return True
    return False


def _parse_module_from_path(rel_posix: str, layers: dict[str, int]) -> tuple[str, str] | None:
    """从 src/<层>/<模块>/... 解析出 (层名, '<层>/<模块>')。"""
    parts = rel_posix.split("/")
    if len(parts) < 4 or parts[0] != "src":
        return None
    layer = parts[1]
    module = parts[2]
    if layer not in layers:
        return None
    return layer, f"{layer}/{module}"


def _strip_cpp_comments_preserve_lines(text: str) -> list[str]:
    """移除 C/C++ 行注释与块注释，同时严格保持原始行号不变。"""
    result_chars: list[str] = []
    i = 0
    n = len(text)
    in_block_comment = False
    in_line_comment = False
    in_string = False
    string_delim = ""

    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""

        if in_line_comment:
            if ch == "\n":
                in_line_comment = False
                result_chars.append("\n")
            i += 1
            continue

        if in_block_comment:
            if ch == "*" and nxt == "/":
                in_block_comment = False
                i += 2
            else:
                if ch == "\n":
                    result_chars.append("\n")
                i += 1
            continue

        if in_string:
            result_chars.append(ch)
            if ch == "\\" and i + 1 < n:
                result_chars.append(nxt)
                i += 2
                continue
            if ch == string_delim or ch == "\n":
                in_string = False
            i += 1
            continue

        if ch == "/" and nxt == "/":
            in_line_comment = True
            i += 2
            continue
        if ch == "/" and nxt == "*":
            in_block_comment = True
            i += 2
            continue
        if ch in ('"', "'"):
            in_string = True
            string_delim = ch
            result_chars.append(ch)
            i += 1
            continue

        result_chars.append(ch)
        i += 1

    return "".join(result_chars).splitlines()


def _match_pair_side(module_id: str, layer: str, pattern: str) -> bool:
    if "/" in pattern:
        return fnmatch.fnmatch(module_id, pattern)
    return layer == pattern


def _resolve_allowed_deps(source_id: str, allowed_map: dict[str, list[str]]) -> list[str] | None:
    if source_id in allowed_map:
        return allowed_map[source_id]
    for key, deps in allowed_map.items():
        if "*" in key and fnmatch.fnmatch(source_id, key):
            return deps
    return None


def _check_module_dependency(
    *,
    source_layer: str,
    source_id: str,
    target_layer: str,
    target_id: str,
    rel_file: str,
    line_no: int,
    origin_desc: str,
    rules: dict[str, Any],
    violations: list[Violation],
) -> None:
    if source_id == target_id:
        return

    layers: dict[str, int] = rules["layers"]
    if target_layer not in layers:
        return

    # 1. R2 / R3：显式禁止对（优先于白名单，以给出最准确的铁律编号）
    for item in rules.get("forbidden_pairs", []):
        pat_a, pat_b = item["pair"]
        rule_id = item.get("rule", "R3")
        reason = item.get("reason", "违反禁止依赖对")
        direct = _match_pair_side(source_id, source_layer, pat_a) and _match_pair_side(
            target_id, target_layer, pat_b
        )
        reverse = _match_pair_side(source_id, source_layer, pat_b) and _match_pair_side(
            target_id, target_layer, pat_a
        )
        if direct or reverse:
            violations.append(
                Violation(
                    file=rel_file,
                    line=line_no,
                    rule=rule_id,
                    message=f"{source_id} -> {target_id} ({origin_desc}): {reason}",
                )
            )
            return

    # 2. R1：严格单向向下依赖
    src_level = layers[source_layer]
    dst_level = layers[target_layer]
    if dst_level > src_level:
        violations.append(
            Violation(
                file=rel_file,
                line=line_no,
                rule="R1",
                message=(
                    f"{source_id} (L{src_level}) -> {target_id} (L{dst_level}) "
                    f"({origin_desc}): 禁止反向向上依赖"
                ),
            )
        )
        return

    # 3. 模块白名单（按 module-map 第三节细粒度控制同层及跨层依赖）
    allowed_deps = _resolve_allowed_deps(source_id, rules.get("module_allowed_deps", {}))
    if allowed_deps is not None:
        if not any(fnmatch.fnmatch(target_id, pat) for pat in allowed_deps):
            allowed_str = ", ".join(allowed_deps) if allowed_deps else "<无>"
            violations.append(
                Violation(
                    file=rel_file,
                    line=line_no,
                    rule="ALLOWLIST",
                    message=(
                        f"{source_id} -> {target_id} ({origin_desc}): "
                        f"不在模块允许依赖白名单中（允许: {allowed_str}）"
                    ),
                )
            )


def _matches_third_party(inc_posix: str, pattern: str) -> bool:
    inc_lower = inc_posix.lower()
    pat_lower = pattern.replace("\\", "/").lower()
    if pat_lower.endswith("/") or "/" in pat_lower or pat_lower.endswith(".h"):
        return inc_lower == pat_lower or inc_lower.startswith(pat_lower) or f"/{pat_lower}" in inc_lower
    # 如 "d2d1" / "dwrite" 等前缀匹配头文件名（如 d2d1.h, d2d1_3.h, dwrite_3.h）
    base_name = posixpath.basename(inc_lower)
    return base_name.startswith(pat_lower)


def _check_source_file(
    file_path: Path,
    repo_root: Path,
    rules: dict[str, Any],
    violations: list[Violation],
) -> None:
    rel_posix = _to_posix(file_path, repo_root)
    mod_info = _parse_module_from_path(rel_posix, rules["layers"])
    if mod_info is None:
        return
    source_layer, source_id = mod_info
    module_root_prefix = f"src/{source_id}/"
    file_dir_posix = posixpath.dirname(rel_posix)

    text = file_path.read_text(encoding="utf-8", errors="replace")
    lines = _strip_cpp_comments_preserve_lines(text)
    global_allowed_headers = {h.lower() for h in rules.get("global_allowed_headers", [])}
    third_party_owners: dict[str, list[str]] = rules.get("third_party_owners", {})

    for line_no, line in enumerate(lines, start=1):
        match = INCLUDE_RE.match(line)
        if not match:
            continue
        inc_raw = match.group(2).strip()
        inc_posix = inc_raw.replace("\\", "/")

        # 全局允许生成的头文件（如 gp/version.h）直接放行
        if inc_posix.lower() in global_allowed_headers:
            continue

        # R5：禁止跨模块引用私有 src/ 或通过 ../ 越出当前模块根
        violated_r5 = False
        if "/src/" in f"/{inc_posix}/" or inc_posix.startswith("src/"):
            violations.append(
                Violation(
                    file=rel_posix,
                    line=line_no,
                    rule="R5",
                    message=f"禁止通过私有路径引用头文件: {inc_raw}",
                )
            )
            violated_r5 = True
        elif ".." in inc_posix.split("/"):
            resolved = posixpath.normpath(posixpath.join(file_dir_posix, inc_posix))
            if not (resolved == module_root_prefix.rstrip("/") or resolved.startswith(module_root_prefix)):
                violations.append(
                    Violation(
                        file=rel_posix,
                        line=line_no,
                        rule="R5",
                        message=f"相对 include 越出当前模块根目录 ({module_root_prefix}): {inc_raw} -> {resolved}",
                    )
                )
                violated_r5 = True

        # R8：第三方头文件归属检查（即使在公开 include/ 下也不得暴露）
        for tp_pattern, owner_dirs in third_party_owners.items():
            if _matches_third_party(inc_posix, tp_pattern):
                allowed = any(
                    rel_posix.startswith(owner.replace("\\", "/").rstrip("/") + "/")
                    for owner in owner_dirs
                )
                if not allowed:
                    owners_str = ", ".join(owner_dirs)
                    violations.append(
                        Violation(
                            file=rel_posix,
                            line=line_no,
                            rule="R8",
                            message=(
                                f"第三方头文件 '{inc_raw}'（匹配 '{tp_pattern}'）"
                                f"仅允许出现在 [{owners_str}] 中"
                            ),
                        )
                    )
                break

        if violated_r5:
            continue

        # 项目内部公开头：#include <gp/<层>/<模块>/...>
        gp_match = GP_INCLUDE_RE.match(inc_posix)
        if gp_match:
            target_layer = gp_match.group(1)
            target_mod = gp_match.group(2)
            target_id = f"{target_layer}/{target_mod}"
            _check_module_dependency(
                source_layer=source_layer,
                source_id=source_id,
                target_layer=target_layer,
                target_id=target_id,
                rel_file=rel_posix,
                line_no=line_no,
                origin_desc=f"#include <{inc_raw}>",
                rules=rules,
                violations=violations,
            )


def _strip_cmake_comments_preserve_lines(text: str) -> str:
    """移除 CMake # 行注释（保留换行与引号内 #）。"""
    out_lines: list[str] = []
    for line in text.splitlines():
        in_quote = False
        buf: list[str] = []
        i = 0
        while i < len(line):
            ch = line[i]
            if ch == "\\" and in_quote and i + 1 < len(line):
                buf.append(ch)
                buf.append(line[i + 1])
                i += 2
                continue
            if ch == '"':
                in_quote = not in_quote
                buf.append(ch)
            elif ch == "#" and not in_quote:
                break
            else:
                buf.append(ch)
            i += 1
        out_lines.append("".join(buf))
    return "\n".join(out_lines)


def _extract_cmake_gp_deps(text: str) -> list[tuple[int, str]]:
    """从 CMakeLists.txt 的 gp_add_* 调用中提取 (行号, 依赖目标名) 列表。"""
    cleaned = _strip_cmake_comments_preserve_lines(text)
    deps: list[tuple[int, str]] = []

    for call_match in CMAKE_GP_CALL_RE.finditer(cleaned):
        start_idx = call_match.end()
        depth = 1
        pos = start_idx
        while pos < len(cleaned) and depth > 0:
            if cleaned[pos] == "(":
                depth += 1
            elif cleaned[pos] == ")":
                depth -= 1
            pos += 1
        body = cleaned[start_idx : pos - 1]
        base_line = cleaned.count("\n", 0, start_idx) + 1

        in_deps_section = False
        for tok_match in re.finditer(r'"[^"]*"|[^\s()]+', body):
            token = tok_match.group(0).strip('"')
            if token in CMAKE_KEYWORDS:
                in_deps_section = token in CMAKE_DEP_KEYWORDS
                continue
            if in_deps_section and token:
                tok_line = base_line + body.count("\n", 0, tok_match.start())
                deps.append((tok_line, token))

    return deps


def _parse_cmake_target_to_module(
    target_token: str,
    rules: dict[str, Any],
) -> tuple[str, str] | None:
    """将 gp::<层>_<模块> 或 gp_<层>_<模块> 映射为 (层名, '<层>/<模块>')。"""
    if target_token in rules.get("global_allowed_targets", []):
        return None

    if target_token.startswith("gp::"):
        rest = target_token[4:]
    elif target_token.startswith("gp_"):
        rest = target_token[3:]
    else:
        return None

    if "_" not in rest:
        return None

    raw_layer, module_name = rest.split("_", 1)
    aliases: dict[str, str] = rules.get("layer_target_aliases", {})
    canonical_layer = aliases.get(raw_layer, raw_layer)
    if canonical_layer not in rules["layers"] or not module_name:
        return None
    return canonical_layer, f"{canonical_layer}/{module_name}"


def _check_cmake_file(
    file_path: Path,
    repo_root: Path,
    rules: dict[str, Any],
    violations: list[Violation],
) -> None:
    rel_posix = _to_posix(file_path, repo_root)
    mod_info = _parse_module_from_path(rel_posix, rules["layers"])
    if mod_info is None:
        return
    source_layer, source_id = mod_info

    text = file_path.read_text(encoding="utf-8", errors="replace")
    for line_no, dep_token in _extract_cmake_gp_deps(text):
        target_info = _parse_cmake_target_to_module(dep_token, rules)
        if target_info is None:
            continue
        target_layer, target_id = target_info
        _check_module_dependency(
            source_layer=source_layer,
            source_id=source_id,
            target_layer=target_layer,
            target_id=target_id,
            rel_file=rel_posix,
            line_no=line_no,
            origin_desc=f"CMake 依赖 {dep_token}",
            rules=rules,
            violations=violations,
        )


def check_repository(repo_root: Path, rules_path: Path | None = None) -> CheckResult:
    repo_root = repo_root.resolve()
    if rules_path is None:
        rules_path = Path(__file__).resolve().parent / "rules.json"
    rules = load_rules(rules_path)
    exempt_patterns: list[str] = rules.get("exempt", [])

    src_dir = repo_root / "src"
    violations: list[Violation] = []
    scanned_sources = 0
    scanned_cmake = 0

    if src_dir.is_dir():
        for path in sorted(src_dir.rglob("*")):
            if not path.is_file():
                continue
            rel_posix = _to_posix(path, repo_root)
            if _is_exempt(rel_posix, exempt_patterns):
                continue
            if path.suffix.lower() in SOURCE_EXTENSIONS:
                scanned_sources += 1
                _check_source_file(path, repo_root, rules, violations)
            elif path.name == "CMakeLists.txt":
                scanned_cmake += 1
                _check_cmake_file(path, repo_root, rules, violations)

    return CheckResult(
        violations=violations,
        scanned_sources=scanned_sources,
        scanned_cmake=scanned_cmake,
    )


def main(argv: list[str] | None = None) -> int:
    # 兼容英文 Windows Runner 默认 cp1252 控制台编码，确保中文报告可正常输出
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")

    default_root = Path(__file__).resolve().parents[2]
    default_rules = Path(__file__).resolve().parent / "rules.json"

    parser = argparse.ArgumentParser(description="GlassPill 依赖铁律自动检查工具")
    parser.add_argument(
        "--root",
        type=Path,
        default=default_root,
        help="仓库根目录路径（默认自动推导）",
    )
    parser.add_argument(
        "--rules",
        type=Path,
        default=default_rules,
        help="规则 JSON 文件路径（默认 tools/check_deps/rules.json）",
    )
    args = parser.parse_args(argv)

    result = check_repository(args.root, args.rules)

    for v in result.violations:
        print(v.format())

    if result.violations:
        print(
            f"[check_deps] FAILED: 发现 {len(result.violations)} 处依赖铁律违规"
            f"（已扫描 {result.scanned_sources} 个源码文件、{result.scanned_cmake} 个 CMakeLists.txt）。"
        )
        return 1

    print(
        f"[check_deps] OK: 未发现依赖铁律违规"
        f"（已扫描 {result.scanned_sources} 个源码文件、{result.scanned_cmake} 个 CMakeLists.txt）。"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
