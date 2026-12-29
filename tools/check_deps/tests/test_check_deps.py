"""tools/check_deps 依赖铁律检查器的单元测试套件。

在临时目录中构造类似 tests/fixtures 风格的微型仓库，覆盖合法依赖与
R1 / R2 / R3 / R5 / R8 / ALLOWLIST 每一条规则的违规样例及 CLI 行为。
"""

from __future__ import annotations

import io
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

CHECK_DEPS_DIR = Path(__file__).resolve().parents[1]
if str(CHECK_DEPS_DIR) not in sys.path:
    sys.path.insert(0, str(CHECK_DEPS_DIR))

import check_deps  # noqa: E402

RULES_PATH = CHECK_DEPS_DIR / "rules.json"
REPO_ROOT = CHECK_DEPS_DIR.parents[1]


class CheckDepsTestCase(unittest.TestCase):
    def _write_files(self, root: Path, files: dict[str, str]) -> None:
        for rel_path, content in files.items():
            full_path = root / rel_path
            full_path.parent.mkdir(parents=True, exist_ok=True)
            full_path.write_text(content, encoding="utf-8")

    def _run_check(self, files: dict[str, str]) -> check_deps.CheckResult:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_files(root, files)
            return check_deps.check_repository(root, RULES_PATH)

    def test_valid_dependencies_and_comments_and_exempt_pass(self) -> None:
        result = self._run_check(
            {
                "src/base/core/include/gp/base/core/result.h": "#pragma once\n",
                "src/base/os/src/version.cpp": (
                    '#include <gp/version.h>\n'
                    '#include <gp/base/core/result.h>\n'
                    '#include "../internal/helper.h"\n'
                    '// #include <gp/engine/hook/hook.h>\n'
                    '/*\n'
                    ' * #include <detours/detours.h>\n'
                    ' */\n'
                ),
                "src/engine/hook/src/detour_tx.cpp": (
                    '#include <gp/engine/hook/hook.h>\n'
                    '#include <gp/engine/safety/guard.h>\n'
                    '#include <gp/base/core/result.h>\n'
                    '#include <detours/detours.h>\n'
                ),
                "src/engine/hook/CMakeLists.txt": (
                    "gp_add_library(\n"
                    "    NAME engine_hook\n"
                    "    SOURCES src/detour_tx.cpp\n"
                    "    PUBLIC_DEPS gp::engine_safety gp::base_core gp::build_version\n"
                    "    PRIVATE_DEPS gp::base_log\n"
                    ")\n"
                ),
                "src/services/symbol_resolver/src/pdb.cpp": (
                    "#include <dbghelp.h>\n"
                    "#include <winhttp.h>\n"
                    "#include <gp/base/pe/pe.h>\n"
                    "#include <gp/contracts/ipc/symbol_protocol.h>\n"
                ),
                "src/services/updater/src/client.cpp": "#include <winhttp.h>\n",
                "src/contracts/ipc/include/gp/contracts/ipc/shared_state.h": (
                    "#pragma once\n"
                    "#include <gp/base/core/result.h>\n"
                    "#include <gp/base/ipc/shared_memory.h>\n"
                    "#include <gp/contracts/ids/ids.h>\n"
                ),
                "src/engine/safety/include/gp/engine/safety/safe_mode.h": (
                    "#pragma once\n"
                    "#include <gp/contracts/ipc/shared_state.h>\n"
                ),
                "src/engine/symbols/src/resolver.cpp": (
                    "#include <gp/engine/safety/guard.h>\n"
                    "#include <gp/engine/runtime/engine_thread.h>\n"
                    "#include <gp/contracts/ipc/symbol_protocol.h>\n"
                    "#include <gp/base/pe/pe.h>\n"
                ),
                "src/engine/dwm/include/gp/engine/dwm/effect.h": (
                    "#pragma once\n"
                    "#include <gp/contracts/settings/taskbar_transparency.h>\n"
                    "#include <gp/base/core/result.h>\n"
                ),
                "src/engine/shell/src/state_source.cpp": (
                    "#include <gp/engine/safety/guard.h>\n"
                    "#include <gp/engine/runtime/engine_thread.h>\n"
                    "#include <gp/contracts/ipc/shared_state.h>\n"
                ),
                "src/engine/xaml/src/tap.cpp": (
                    "#include <winrt/Windows.UI.Xaml.h>\n"
                    "#include <gp/engine/safety/guard.h>\n"
                    "#include <gp/engine/runtime/engine_thread.h>\n"
                    "#include <gp/engine/hook/hook_registry.h>\n"
                    "#include <gp/contracts/ids/ids.h>\n"
                    "#include <gp/contracts/settings/general.h>\n"
                ),
                "src/apps/loader/src/entry.cpp": (
                    "#include <winrt/Windows.UI.Xaml.Hosting.h>\n"
                    "#include <gp/features/taskbar_transparency/feature.h>\n"
                    "#include <gp/engine/runtime/runtime.h>\n"
                    "#include <gp/services/registration/reg.h>\n"
                ),
                "src/ui/framework/src/renderer.cpp": (
                    "#include <d2d1_3.h>\n"
                    "#include <dwrite_3.h>\n"
                    "#include <gp/base/core/result.h>\n"
                ),
                "src/features/taskbar_transparency/CMakeLists.txt": (
                    "gp_add_library(\n"
                    "    NAME feature_taskbar_transparency\n"
                    "    SOURCES src/feature.cpp\n"
                    "    PRIVATE_DEPS gp::engine_dwm gp::engine_xaml gp::contracts_settings gp::base_log\n"
                    ")\n"
                ),
                # 豁免目录：即使引用任意第三方或模块也不报错
                "tools/smoke/main.cpp": "#include <detours/detours.h>\n#include <gp/engine/hook/hook.h>\n",
                "tests/unit/engine/hook/hook_test.cpp": "#include <detours/detours.h>\n",
            }
        )
        self.assertEqual(result.violations, [])

    def test_r1_upward_dependency_in_include_and_cmake(self) -> None:
        result = self._run_check(
            {
                "src/base/core/src/bad.cpp": "#include <gp/contracts/ids/ids.h>\n",
                "src/contracts/ids/CMakeLists.txt": (
                    "gp_add_library(\n"
                    "    NAME contracts_ids\n"
                    "    INTERFACE\n"
                    "    PUBLIC_DEPS gp::engine_safety\n"
                    ")\n"
                ),
            }
        )
        rules = [v.rule for v in result.violations]
        self.assertEqual(rules, ["R1", "R1"])
        self.assertEqual(result.violations[0].file, "src/base/core/src/bad.cpp")
        self.assertEqual(result.violations[0].line, 1)
        self.assertEqual(result.violations[1].file, "src/contracts/ids/CMakeLists.txt")
        self.assertEqual(result.violations[1].line, 4)

    def test_r2_cross_feature_dependency_in_include_and_cmake(self) -> None:
        result = self._run_check(
            {
                "src/features/taskbar_transparency/src/bad.cpp": (
                    "#include <gp/features/start_menu/api.h>\n"
                ),
                "src/features/start_menu/CMakeLists.txt": (
                    "gp_add_library(\n"
                    "    NAME feature_start_menu\n"
                    "    SOURCES src/a.cpp\n"
                    "    PRIVATE_DEPS gp::feature_context_menu\n"
                    ")\n"
                ),
            }
        )
        self.assertEqual([v.rule for v in result.violations], ["R2", "R2"])

    def test_r3_engine_services_ui_isolation(self) -> None:
        result = self._run_check(
            {
                "src/engine/runtime/src/a.cpp": "#include <gp/services/injector/inj.h>\n",
                "src/services/autostart/src/b.cpp": "#include <gp/ui/framework/window.h>\n",
                "src/ui/framework/CMakeLists.txt": (
                    "gp_add_library(\n"
                    "    NAME ui_framework\n"
                    "    SOURCES src/w.cpp\n"
                    "    PRIVATE_DEPS gp::engine_dwm\n"
                    ")\n"
                ),
                "src/services/injector/src/c.cpp": "#include <gp/services/registration/reg.h>\n",
            }
        )
        self.assertEqual([v.rule for v in result.violations], ["R3", "R3", "R3", "R3"])

    def test_allowlist_same_layer_disallowed_dep(self) -> None:
        result = self._run_check(
            {
                "src/engine/dwm/src/a.cpp": "#include <gp/engine/hook/hook.h>\n",
                "src/base/core/CMakeLists.txt": (
                    "gp_add_library(\n"
                    "    NAME base_core\n"
                    "    SOURCES src/a.cpp\n"
                    "    PRIVATE_DEPS gp::base_os\n"
                    ")\n"
                ),
            }
        )
        self.assertEqual([v.rule for v in result.violations], ["ALLOWLIST", "ALLOWLIST"])

    def test_engine_internal_dag_prevents_cycles(self) -> None:
        result = self._run_check(
            {
                "src/engine/runtime/src/bad_hook.cpp": "#include <gp/engine/hook/hook_registry.h>\n",
                "src/engine/runtime/src/bad_shell.cpp": "#include <gp/engine/shell/state_source.h>\n",
                "src/engine/hook/src/bad_xaml.cpp": "#include <gp/engine/xaml/early_attach.h>\n",
                "src/engine/hook/CMakeLists.txt": (
                    "gp_add_library(\n"
                    "    NAME engine_hook\n"
                    "    SOURCES src/bad_xaml.cpp\n"
                    "    PRIVATE_DEPS gp::engine_xaml\n"
                    ")\n"
                ),
            }
        )
        self.assertEqual([v.rule for v in result.violations], ["ALLOWLIST", "ALLOWLIST", "ALLOWLIST", "ALLOWLIST"])

    def test_r5_private_src_and_parent_escape(self) -> None:
        result = self._run_check(
            {
                "src/engine/runtime/src/a.cpp": (
                    '#include <gp/engine/safety/src/internal.h>\n'
                    '#include "../../safety/include/gp/engine/safety/guard.h"\n'
                ),
            }
        )
        self.assertEqual([v.rule for v in result.violations], ["R5", "R5"])
        self.assertEqual([v.line for v in result.violations], [1, 2])

    def test_r8_third_party_owners_and_public_header_leak(self) -> None:
        result = self._run_check(
            {
                # 公开头泄露 detours（即便在 engine/hook 模块内也不允许出现在 include/）
                "src/engine/hook/include/gp/engine/hook/leak.h": "#include <detours/detours.h>\n",
                # 非归属模块引用 dbghelp / winhttp / XAML / d2d1 / dwrite
                "src/engine/symbols/src/bad_pdb.cpp": "#include <DbgHelp.h>\n",
                "src/engine/symbols/src/bad_http.cpp": "#include <winhttp.h>\n",
                "src/features/taskbar_transparency/src/bad_xaml.cpp": (
                    "#include <winrt/Windows.UI.Xaml.Controls.h>\n"
                ),
                "src/apps/settings/src/bad_d2d.cpp": "#include <d2d1_1.h>\n#include <dwrite.h>\n",
            }
        )
        self.assertEqual([v.rule for v in result.violations], ["R8", "R8", "R8", "R8", "R8", "R8"])

    def test_cli_exit_code_and_output_format(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_files(
                root,
                {
                    "src/base/core/src/fail.cpp": "\n#include <detours/detours.h>\n",
                },
            )
            buf = io.StringIO()
            with redirect_stdout(buf):
                code = check_deps.main(["--root", str(root), "--rules", str(RULES_PATH)])
            output = buf.getvalue()
            self.assertEqual(code, 1)
            self.assertIn("src/base/core/src/fail.cpp:2 R8 ", output)

    def test_desktop_assembly_and_service_contracts(self) -> None:
        files = {
            "src/apps/desktop/CMakeLists.txt": (
                "gp_add_executable(NAME desktop DEPS gp::ui_desktop gp::ui_framework "
                "gp::services_session gp::contracts_ipc gp::base_math)"
            ),
            "src/ui/desktop/src/view.cpp": "#include <gp/ui/framework/metrics.h>\n#include <gp/base/math/curve.h>",
            "src/base/math/src/curve.cpp": '#include <cmath>\n#include "curve.h"',
            "src/base/math/src/curve.h": "#include <array>",
        }
        for service in ("profile", "displays", "activity", "session", "catalog", "desktop_icons",
                        "dock", "zones", "widgets", "wallpaper", "themes"):
            files[f"src/services/{service}/src/data.cpp"] = (
                "#include <gp/contracts/ipc/protocol.h>\n#include <gp/base/core/result.h>"
            )
        self.assertEqual(self._run_check(files).violations, [])

    def test_desktop_denied_edges(self) -> None:
        cases = [
            ("ui/desktop/src/view.cpp", "#include <gp/engine/runtime/runtime.h>", "R3"),
            ("ui/desktop/src/view.cpp", "#include <gp/contracts/ipc/protocol.h>", "ALLOWLIST"),
            ("ui/desktop/src/view.cpp", "#include <dwrite.h>", "R8"),
            ("services/session/src/session.cpp", "#include <gp/services/activity/policy.h>", "R3"),
            ("services/activity/CMakeLists.txt", "gp_add_library(NAME services_activity PRIVATE_DEPS gp::service_session)", "R3"),
            ("services/widgets/CMakeLists.txt", "target_link_libraries(gp_services_widgets PRIVATE winhttp.lib)", "R8"),
            ("apps/desktop/CMakeLists.txt", 'target_link_libraries(gp_desktop PRIVATE "gp::ui_desktop;gp_engine_dwm")', "ALLOWLIST"),
            ("apps/desktop/src/main.cpp", "#include <gp/features/taskbar_transparency/factory.h>", "ALLOWLIST"),
            ("apps/settings/src/main.cpp", "#include <gp/ui/desktop/view.h>", "ALLOWLIST"),
            ("apps/loader/src/main.cpp", "#include <gp/features/start_menu/old.h>", "ALLOWLIST"),
            ("base/math/src/a.cpp", '#include "windows.h"', "PURE"),
            ("base/math/src/a.cpp", "#include <gp/base/core/win32.h>", "ALLOWLIST"),
            ("base/math/CMakeLists.txt", "gp_add_library(NAME base_math PRIVATE_DEPS user32)", "PURE"),
        ]
        for path, content, expected in cases:
            with self.subTest(path=path, content=content):
                result = self._run_check({"src/" + path: content})
                self.assertEqual([v.rule for v in result.violations], [expected])

    def test_explorer_network_and_recovery(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            path = "src/apps/loader/src/entry.cpp"
            for header, expected in [("gp/contracts/ipc/protocol.h", []), ("WinInet.h", ["R9"]),
                                     ("WinInet.h", ["R9"]), ("gp/contracts/ipc/protocol.h", [])]:
                self._write_files(root, {path: f"\ufeff#include <{header}>\n"})
                result = check_deps.check_repository(root, RULES_PATH)
                self.assertEqual([v.rule for v in result.violations], expected)
        for module in ("engine/runtime", "features/taskbar_transparency", "services/registration", "base/os"):
            with self.subTest(module=module):
                result = self._run_check({
                    f"src/{module}/src/network.cc": "#include <WinSock2.h>\n#include <ws2tcpip.h>",
                    f"src/{module}/CMakeLists.txt": "target_link_libraries(gp_test PRIVATE WS2_32.lib)",
                })
                self.assertEqual([v.rule for v in result.violations], ["R9"] * 3)

    def test_explicit_registration_on_both_ends(self) -> None:
        for path, content in [
            ("src/features/unlisted/README.md", ""),
            ("src/services/unlisted/src/a.cpp", "#include <gp/contracts/ipc/protocol.h>"),
            ("src/other/thing/CMakeLists.txt", ""),
            ("src/engine/loose.h", ""),
            ("src/apps/desktop/src/main.cpp", "#include <gp/services/unlisted/a.h>"),
            ("src/apps/desktop/CMakeLists.txt", "gp_add_executable(NAME desktop DEPS gp::services_unlisted)"),
            ("src/apps/host/CMakeLists.txt", "target_link_libraries(gp_host PRIVATE gp::other_thing)"),
        ]:
            with self.subTest(path=path):
                result = self._run_check({path: content})
                self.assertEqual([v.rule for v in result.violations], ["UNREGISTERED"])

    def test_missing_source_is_a_probe_error(self) -> None:
        with tempfile.TemporaryDirectory() as tmp, redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(check_deps.main(["--root", tmp]), 2)
            self.assertIn("缺少源目录", errors.getvalue())

    def test_current_repository_has_no_violations(self) -> None:
        result = check_deps.check_repository(REPO_ROOT, RULES_PATH)
        self.assertEqual(
            result.violations,
            [],
            msg="当前仓库存在依赖铁律违规:\n" + "\n".join(v.format() for v in result.violations),
        )


if __name__ == "__main__":
    unittest.main()
