#!/usr/bin/env python3
"""GlassPill 依赖铁律静态检查工具。

扫描 src/ 下的 C++ 源文件/头文件与各模块 CMakeLists.txt，
依据 rules.json 校验模块登记、白名单及 R1/R2/R3/R5/R8/R9 的静态边界。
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


SOURCE_EXTENSIONS = {".h", ".hpp", ".hh", ".hxx", ".c", ".cc", ".cpp", ".cxx", ".ipp", ".inl", ".ixx"}

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')
GP_INCLUDE_RE = re.compile(r"^gp/([^/]+)/([^/]+)(?:/|$)")

CMAKE_GP_CALL_RE = re.compile(
    r"\b(gp_add_library|gp_add_executable|gp_add_shared_library|target_link_libraries)\s*\(",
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


def _in_explorer(source_id: str, rules: dict[str, Any]) -> bool:
    return any(fnmatch.fnmatchcase(source_id, pat) for pat in rules["explorer"]["modules"])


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
    if target_id not in rules["module_allowed_deps"]:
        violations.append(Violation(rel_file, line_no, "UNREGISTERED",
                                    f"{source_id} -> {target_id} ({origin_desc}): 目标模块未登记"))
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
    allowed_deps = rules["module_allowed_deps"][source_id]
    if not any(fnmatch.fnmatchcase(target_id, pat) for pat in allowed_deps):
        allowed_str = ", ".join(allowed_deps) if allowed_deps else "<无>"
        violations.append(Violation(rel_file, line_no, "ALLOWLIST",
                                    f"{source_id} -> {target_id} ({origin_desc}): "
                                    f"不在模块允许依赖白名单中（允许: {allowed_str}）"))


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

    text = file_path.read_text(encoding="utf-8-sig", errors="replace")
    lines = _strip_cpp_comments_preserve_lines(text)
    global_allowed_headers = {h.lower() for h in rules.get("global_allowed_headers", [])}
    third_party_owners: dict[str, list[str]] = rules.get("third_party_owners", {})
    pure_headers = rules["pure_modules"].get(source_id)
    network_headers = rules["explorer"]["network_headers"] if _in_explorer(source_id, rules) else []

    for line_no, line in enumerate(lines, start=1):
        match = INCLUDE_RE.match(line)
        if not match:
            continue
        inc_raw = match.group(2).strip()
        inc_posix = inc_raw.replace("\\", "/").lower()

        # 全局允许生成的头文件（如 gp/version.h）直接放行
        if inc_posix in global_allowed_headers:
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

        inc_posix = posixpath.normpath(inc_posix)
        # R8：保留旧诊断。WinHTTP 同时命中 R9 时只报一次。
        owner_violation = False
        for tp_pattern, owner_dirs in third_party_owners.items():
            if _matches_third_party(inc_posix, tp_pattern):
                allowed = any(
                    rel_posix.startswith(owner.replace("\\", "/").rstrip("/") + "/")
                    for owner in owner_dirs
                )
                if not allowed:
                    owner_violation = True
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

        if violated_r5 or owner_violation:
            continue

        if any(_matches_third_party(inc_posix, pat) for pat in network_headers):
            violations.append(Violation(rel_posix, line_no, "R9", f"Explorer 禁止网络头: {inc_raw}"))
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
        elif pure_headers is not None and inc_posix not in pure_headers:
            # 本地引号头也会被逐个扫描，不能用引号放行系统搜索路径。
            local = file_path.parent / inc_posix
            if not (match.group(1) == '"' and local.is_file()
                    and local.resolve().is_relative_to(repo_root / "src" / source_id)):
                violations.append(Violation(rel_posix, line_no, "PURE", f"纯计算模块禁止外部头: {inc_raw}"))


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

        link_call = call_match.group(1).lower() == "target_link_libraries"
        in_deps_section = link_call
        for index, tok_match in enumerate(re.finditer(r'"[^"]*"|[^\s()]+', body)):
            token = tok_match.group(0).strip('"')
            if link_call and (index == 0 or token in {"PUBLIC", "PRIVATE", "INTERFACE"}):
                continue
            if not link_call and token in CMAKE_KEYWORDS:
                in_deps_section = token in CMAKE_DEP_KEYWORDS
                continue
            if in_deps_section and token:
                tok_line = base_line + body.count("\n", 0, tok_match.start())
                deps.extend((tok_line, part) for part in token.split(";") if part)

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
        return "apps", f"apps/{rest}"

    raw_layer, module_name = rest.split("_", 1)
    aliases: dict[str, str] = rules.get("layer_target_aliases", {})
    canonical_layer = aliases.get(raw_layer, raw_layer)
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

    text = file_path.read_text(encoding="utf-8-sig", errors="replace")
    for line_no, dep_token in _extract_cmake_gp_deps(text):
        lib = dep_token.lower().removesuffix(".lib")
        if _in_explorer(source_id, rules) and lib in rules["explorer"]["network_libraries"]:
            violations.append(Violation(rel_posix, line_no, "R9", f"Explorer 禁止网络库: {dep_token}"))
            continue
        header = rules["library_headers"].get(lib)
        if header and f"src/{source_id}/src" not in rules["third_party_owners"][header]:
            violations.append(Violation(rel_posix, line_no, "R8", f"模块无权链接: {dep_token}"))
            continue
        target_info = _parse_cmake_target_to_module(dep_token, rules)
        if target_info is None:
            if source_id in rules["pure_modules"] and dep_token not in rules["global_allowed_targets"]:
                violations.append(Violation(rel_posix, line_no, "PURE", f"纯计算模块禁止外部库: {dep_token}"))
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

    if not src_dir.is_dir():
        raise FileNotFoundError(f"缺少源目录: {src_dir}")
    for path in sorted(src_dir.rglob("*")):
        rel_posix = _to_posix(path, repo_root)
        if _is_exempt(rel_posix, exempt_patterns):
            continue
        parts = path.relative_to(src_dir).parts
        # 即使只有 README 或目录为空，也须显式登记。每个未登记目录只报告一次。
        if path.is_dir():
            if len(parts) == 1 and parts[0] not in rules["layers"]:
                violations.append(Violation(rel_posix, 1, "UNREGISTERED", "未登记的层"))
            elif len(parts) == 2 and parts[0] in rules["layers"] and "/".join(parts) not in rules["module_allowed_deps"]:
                violations.append(Violation(rel_posix, 1, "UNREGISTERED", "未登记的模块"))
            continue
        if len(parts) >= 3 and "/".join(parts[:2]) not in rules["module_allowed_deps"]:
            continue
        if path.suffix.lower() in SOURCE_EXTENSIONS:
            if len(parts) < 3:
                violations.append(Violation(rel_posix, 1, "UNREGISTERED", "源码必须属于已登记模块"))
                continue
            scanned_sources += 1
            _check_source_file(path, repo_root, rules, violations)
        elif path.name.lower() == "cmakelists.txt":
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

    try:
        result = check_repository(args.root, args.rules)
    except (OSError, ValueError, KeyError) as exc:
        print(f"[check_deps] ERROR: {exc}", file=sys.stderr)
        return 2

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
