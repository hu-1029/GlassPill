"""发布页与内部符号归档的离线回归。"""

import hashlib
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

from scripts.release import archive_symbols, release_page


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.assets = self.root / "assets"
        self.assets.mkdir()
        self.summary = self.root / "preview.md"

    def prepare(self):
        names = [f"GlassPill-1.0.2.72-{arch}.msi" for arch in ("x64", "arm64")]
        names.append("GlassPill-1.0.2.72-source.zip")
        lines = []
        for name in names:
            data = name.encode()
            (self.assets / name).write_bytes(data)
            lines.append(f"{hashlib.sha256(data).hexdigest()}  {name}\n")
        (self.assets / "SHA256SUMS.txt").write_text("".join(lines), encoding="utf-8")
        return names + ["SHA256SUMS.txt"]

    def generate(self, status, draft=False):
        env = dict(TAG="v1.0.2", STATUS=status, GITHUB_SERVER_URL="https://github.com",
                   GITHUB_REPOSITORY="example/GlassPill", GITHUB_SHA="a" * 40, GITHUB_RUN_ID="1234",
                   GITHUB_RUN_NUMBER="72", GITHUB_STEP_SUMMARY=str(self.summary))
        args = ["release_page.py", str(self.assets)] + (["--draft"] if draft else [])
        with patch.dict(os.environ, env), patch.object(sys, "argv", args), patch("subprocess.run") as gh:
            release_page.main()
        return self.summary.read_text(encoding="utf-8"), gh

    def test_unsigned_draft_only_uploads_public_files(self):
        names = self.prepare()
        page, gh = self.generate("unsigned", draft=True)
        gh.assert_called_once()
        cmd = gh.call_args.args[0]
        self.assertIn("--draft", cmd)
        self.assertEqual(cmd[cmd.index("--title") + 1], "GlassPill v1.0.2")
        self.assertEqual(cmd[-4:], [self.assets / name for name in names])
        self.assertEqual(gh.call_args.kwargs["input"].decode(), page)
        for text in ("未签名", "已签名", "unsigned", "未知发布者"):
            self.assertNotIn(text, page)
        self.assertIn("SHA-256 校验清单", page)
        prefix = "https://github.com/example/GlassPill/releases/download/v1.0.2/"
        for name in names:
            self.assertIn(prefix + name, page)
        links = [line for line in page.splitlines() if "](" in line]
        self.assertIn(names[0], links[0])
        self.assertIn(names[1], links[1])
        self.assertIn("GPL-3.0-only", page)
        self.assertIn("独立签名", page)
        self.assertIn("稍后安装", page)
        self.assertNotIn("<!--GlassPill-Update-v1:", page)
        self.assertEqual(page.count("<details>"), 2)
        self.assertNotIn("symbols", page)

    def test_signed_preview_does_not_create_release(self):
        names = self.prepare()
        page, gh = self.generate("signed")
        gh.assert_not_called()
        self.assertIn("已签名", page)
        self.assertNotIn("-unsigned", page)
        self.assertNotIn("未签名", page)
        self.assertIn(names[1], page)

    def test_reject_symbols_even_if_in_checklist(self):
        self.prepare()
        (self.assets / "private.zip.gpg").write_bytes(b"x")
        with (self.assets / "SHA256SUMS.txt").open("a", encoding="utf-8") as f:
            f.write(f"{hashlib.sha256(b'x').hexdigest()}  private.zip.gpg\n")
        with self.assertRaisesRegex(ValueError, "exactly"):
            self.generate("unsigned", draft=True)

    def test_reject_stale_checksum(self):
        names = self.prepare()
        (self.assets / names[0]).write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "SHA256SUMS"):
            self.generate("unsigned", draft=True)

    def test_reject_old_msi_names(self):
        names = self.prepare()
        (self.assets / names[0]).rename(self.assets / names[0].replace(".msi", "-unsigned.msi"))
        with self.assertRaisesRegex(ValueError, "exactly"):
            self.generate("unsigned", draft=True)

    def test_missing_public_key_or_pdb_never_archives_plaintext(self):
        dest = self.root / "symbols"
        with self.assertRaisesRegex(ValueError, "GP_SYMBOL_RECIPIENT"):
            archive_symbols.archive(self.root, dest, "test", "")
        with self.assertRaises(FileNotFoundError):
            archive_symbols.archive(self.root, dest, "test", "-----BEGIN PGP PUBLIC KEY BLOCK-----")
        self.assertFalse(dest.exists())
