"""scripts/i18n_check.py 的单元测试套件。"""

from __future__ import annotations

from contextlib import redirect_stdout
import io
from pathlib import Path
import sys
import tempfile
import unittest

SCRIPTS_DIR = Path(__file__).resolve().parents[1]
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import i18n_check  # noqa: E402

REPO_I18N_DIR = SCRIPTS_DIR.parent / "resources" / "i18n"


class I18nCheckTestCase(unittest.TestCase):
    def _write_files(self, root: Path, files: dict[str, str | bytes]) -> None:
        for name, content in files.items():
            target = root / name
            if isinstance(content, bytes):
                target.write_bytes(content)
            else:
                target.write_text(content, encoding="utf-8")

    def _run(self, files: dict[str, str | bytes]) -> i18n_check.CheckResult:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_files(root, files)
            return i18n_check.check_i18n_directory(root)

    def test_valid_aligned_resources_pass(self) -> None:
        result = self._run(
            {
                "zh-CN.json": (
                    '{\n'
                    '  "settings.taskbar.effect.acrylic": "亚克力",\n'
                    '  "host.warning.feature_faulted": "功能 {feature} 异常（字面量 {{ok}}）"\n'
                    '}\n'
                ),
                "en-US.json": (
                    '{\n'
                    '  "settings.taskbar.effect.acrylic": "Acrylic",\n'
                    '  "host.warning.feature_faulted": "Feature {feature} failed (literal {{ok}})"\n'
                    '}\n'
                ),
            }
        )
        self.assertEqual(result.issues, [])
        self.assertEqual(result.key_counts, {"zh-CN": 2, "en-US": 2})

    def test_missing_keys_in_either_language_fail(self) -> None:
        result = self._run(
            {
                "zh-CN.json": '{"settings.general.title": "通用", "settings.general.only_zh": "仅中文"}',
                "en-US.json": '{"settings.general.title": "General", "settings.general.only_en": "Only EN"}',
            }
        )
        codes = [(i.file, i.code) for i in result.issues]
        self.assertIn(("en-US.json", "MISSING_KEY"), codes)
        self.assertIn(("zh-CN.json", "MISSING_KEY"), codes)

    def test_duplicate_key_detected(self) -> None:
        result = self._run(
            {
                "zh-CN.json": '{"settings.general.title": "通用", "settings.general.title": "通用2"}',
                "en-US.json": '{"settings.general.title": "General"}',
            }
        )
        self.assertEqual([i.code for i in result.issues], ["DUPLICATE_KEY"])

    def test_non_flat_non_string_and_empty_values_fail(self) -> None:
        result = self._run(
            {
                "zh-CN.json": (
                    '{"settings.general.nested": {"a": "b"}, '
                    '"settings.general.num": 42, '
                    '"settings.general.empty": "   "}'
                ),
                "en-US.json": (
                    '{"settings.general.nested": "ok", '
                    '"settings.general.num": "ok", '
                    '"settings.general.empty": "ok"}'
                ),
            }
        )
        codes = [i.code for i in result.issues]
        self.assertIn("NON_STRING_VALUE", codes)
        self.assertIn("EMPTY_VALUE", codes)

    def test_invalid_key_format_fails(self) -> None:
        result = self._run(
            {
                "zh-CN.json": '{"short.key": "短键", "Settings.Bad.Case": "大写"}',
                "en-US.json": '{"short.key": "Short", "Settings.Bad.Case": "Upper"}',
            }
        )
        self.assertEqual([i.code for i in result.issues].count("INVALID_KEY_FORMAT"), 4)

    def test_placeholder_mismatch_fails(self) -> None:
        result = self._run(
            {
                "zh-CN.json": '{"host.warning.conflict": "检测到 {software}"}',
                "en-US.json": '{"host.warning.conflict": "Detected {app}"}',
            }
        )
        self.assertEqual([i.code for i in result.issues], ["PLACEHOLDER_MISMATCH"])

    def test_missing_file_invalid_json_and_bom_fail(self) -> None:
        missing = self._run({"zh-CN.json": '{"settings.general.title": "通用"}'})
        self.assertEqual([i.code for i in missing.issues], ["MISSING_FILE"])

        bad_json = self._run({"zh-CN.json": "{broken", "en-US.json": "[]"})
        self.assertEqual([i.code for i in bad_json.issues], ["INVALID_JSON", "NOT_OBJECT"])

        bom = self._run(
            {
                "zh-CN.json": b'\xef\xbb\xbf{"settings.general.title": "\xe9\x80\x9a\xe7\x94\xa8"}',
                "en-US.json": '{"settings.general.title": "General"}',
            }
        )
        self.assertEqual([i.code for i in bom.issues], ["UTF8_BOM"])

    def test_cli_exit_codes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write_files(
                root,
                {
                    "zh-CN.json": '{"settings.general.title": "通用"}',
                    "en-US.json": '{"settings.general.title": "General"}',
                },
            )
            ok_buf = io.StringIO()
            with redirect_stdout(ok_buf):
                ok_code = i18n_check.main(["--dir", str(root)])
            self.assertEqual(ok_code, 0)
            self.assertIn("[i18n_check] OK", ok_buf.getvalue())

            self._write_files(root, {"en-US.json": "{}"})
            fail_buf = io.StringIO()
            with redirect_stdout(fail_buf):
                fail_code = i18n_check.main(["--dir", str(root)])
            self.assertEqual(fail_code, 1)
            self.assertIn("[i18n_check] FAILED", fail_buf.getvalue())

    def test_repository_resources_are_valid_and_aligned(self) -> None:
        result = i18n_check.check_i18n_directory(REPO_I18N_DIR)
        self.assertEqual(
            result.issues,
            [],
            msg="仓库多语言资源检查未通过:\n" + "\n".join(i.format() for i in result.issues),
        )
        self.assertGreater(result.key_counts.get("zh-CN", 0), 0)
        self.assertEqual(result.key_counts.get("zh-CN"), result.key_counts.get("en-US"))


if __name__ == "__main__":
    unittest.main()
