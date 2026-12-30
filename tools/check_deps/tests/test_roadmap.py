"""用现有 lint 的 unittest 入口核对 R6 迁移，不读本地试排，不写正式进度。"""

import hashlib
import json
from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "scripts" / "roadmap"))
import render  # noqa: E402


def title_digest(steps, keys):
    # 仅锁定迁移身份。允许随后按证据复验、延期、核销和重开。
    rows = (key + " " + steps[key]["title"] for key in sorted(keys))
    return hashlib.sha256("\n".join(rows).encode()).hexdigest()


class RoadmapTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.readme, cls.html = render.build()
        payload = re.search(r'<script id="roadmapData" type="application/json">(.*?)</script>', cls.html, re.S)
        cls.data = json.loads(payload[1])
        cls.steps = {s["id"]: s for b in cls.data["boards"] for s in b["steps"]}

    def test_migration_identity_and_gaps(self):
        last = (19, 7, 6, 3, 4, 6, 7, 4, 5, 20, 24, 6, 6, 6, 9, 8, 6, 10, 7, 8, 6, 5)
        gaps = {"B00-S11", "B00-S13", "B09-S13", "B13-S1", "B13-S2", "B13-S3"}
        ids = {f"B{b:02}-S{i}" for b, end in enumerate(last) for i in range(1, end + 1)} - gaps
        self.assertEqual(set(self.steps), ids)
        history = ids - set(self.data["order"])
        self.assertEqual(len(history), 67)
        self.assertTrue(all(self.steps[k]["done"] and self.steps[k]["output"] for k in history))
        retest = {k for k, s in self.steps.items() if s.get("retest")}
        self.assertEqual(retest, {"B11-S4", "B11-S5"})
        # d1519db 的 69 项与 8963569 的四个新板块分开比较，浅检出也能执行。
        self.assertEqual(title_digest(self.steps, history | retest),
                         "f2943e4cb473a668a7ab8c0399aa036d41a87450ad51f5d9d56537be3dc38040")
        reused = {k for k in ids if k[:3] in {"B14", "B15", "B16", "B17"}}
        self.assertTrue(reused.isdisjoint(history | retest))
        self.assertEqual(title_digest(self.steps, reused),
                         "a8e80f097c99ef3355c1a15a873693dcf390ba6710f5e0878902026defbd6cd3")
        self.assertEqual({k for k, s in self.steps.items() if s.get("settle")},
                         {"B09-S20", "B14-S9", "B15-S8", "B17-S10", "B18-S7"})

    def test_states_come_from_markdown(self):
        for board in self.data["boards"]:
            text = render.read(render.DOCS / board["file"])
            for mark, key, _ in render.HEADER.findall(text):
                s = self.steps[key]
                self.assertEqual(s["done"], mark == "[x]", key)
                self.assertEqual(bool(s.get("excluded")), mark == "[~]", key)
                self.assertEqual(bool(s.get("deferred")), mark == "🟡✓", key)
                self.assertEqual(bool(s.get("evidence")), s["done"] and key in self.data["order"], key)
            for meta in re.findall(r"^<!-- R6 (.+) -->$", text, re.M):
                self.assertFalse({"done", "excluded", "deferred", "evidence", "proposed"} & json.loads(meta).keys())

    def test_state_transitions_in_isolation(self):
        source = next(render.DOCS.glob("B00-*.md"))
        parts = re.split(r"(?=^- .*?\*\*B00-S\d+\*\*)", render.read(source), flags=re.M)
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / source.name

            def parse(key, mark, evidence, note=None):
                block = next(p for p in parts[1:] if f"**{key}**" in p.splitlines()[0])
                block = re.sub(r"^- .*? \*\*", "- " + mark + " **", block)
                block = re.sub(r"^> 证据　.*$", "> 证据　" + evidence, block, flags=re.M)
                if note is not None:
                    block = block.replace("> 证据　", f"> 待复验　{note}\n> 证据　", 1)
                path.write_text(parts[0] + block, encoding="utf-8")
                return render.parse_board(path)["steps"][0]

            with self.assertRaises(ValueError):
                parse("B00-S1", "[x]", "—")
            reason = "原因｜替代｜复测｜确认"
            with self.assertRaises(ValueError):
                parse("B00-S1", "[~]", reason)
            with self.assertRaises(ValueError):
                parse("B00-S12", "[~]", "原因｜替代")
            held = parse("B00-S12", "[~]", reason)
            self.assertFalse(held["done"])
            self.assertEqual(held["excluded"], reason)
            self.assertEqual(parse("B00-S1", "[x]", "样本记录")["evidence"], "样本记录")
            note = "代码已完成，待 Win11 实测"
            pending = parse("B00-S1", "🟡✓", "构建记录", note)
            self.assertTrue(pending["proposed"] and pending["deferred"])
            self.assertEqual(pending["pendingNote"], note)
            self.assertFalse(pending["done"])
            self.assertNotIn("retest", pending)
            self.assertNotIn("evidence", pending)
            for mark, evidence, detail in [("🟡✓", "—", note), ("🟡✓", "构建记录", None), ("[x]", "构建记录", note)]:
                with self.assertRaises(ValueError):
                    parse("B00-S1", mark, evidence, detail)

    def test_rebuild_and_revision_guard(self):
        self.assertEqual(render.build(), (self.readme, self.html))
        self.assertEqual(render.read(render.INDEX), self.html)
        self.assertEqual(render.read(render.DOCS / "README.md"), self.readme)
        self.assertIn("glasspill_formal_r6_", self.html)
        self.assertNotIn("__PLAN_ID__", self.html)
        with tempfile.TemporaryDirectory() as folder, patch.object(render, "DOCS", Path(folder)):
            (render.DOCS / "r6.json").write_text('{"revision":"R5"}', encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "不可覆盖"):
                render.build()

    def test_design_sources(self):
        for i in range(7, 25):
            s = self.steps[f"B10-S{i}"]
            self.assertTrue(s["proposed"])
            self.assertIn("docs/roadmap/03-界面设计.md", s["prompt"])
            self.assertIn("【界面分批开放】", s["prompt"])
            self.assertIn("【证据与收尾】", s["prompt"])
        # 原型仅作设计参考。替换文件必须同步复核来源与许可。
        design = render.read(render.DOCS / "03-界面设计.md").split("## 七、R6 界面原型参考图")[1]
        self.assertIn("不得从截图提取素材用于产品分发", design)
        self.assertEqual(design.count("https://images.unsplash.com/photo-"), 7)
        self.assertNotRegex(design, r"(?i)file:|[a-z]:[\\/](?!/)")
        assets = {
            "Lucide-LICENSE.txt": "b495047bd93a9b06913511076f504daba17d5bbeb3e0650f3bb53a4220329c57",
            "ui-1.jpg": "165101740117edc7ec7f62be266c75510aef5e56c48cf1f79c7ec2ecdc7cd584",
            "ui-2.jpg": "a5912693748ed9fe53ec820bddc75bb933e9859a2503a46052f30420495e20ba",
            "ui-3.jpg": "498a1acc7e213cf5903f0b66084ba2e4154fe08536fc166d423564176c5fae35",
            "ui-4.jpg": "46b9164112497c67bf78d425da8facb2c643da0da35d0eacdc630a9f4ce71fce",
            "ui-5.jpg": "292fcc420f1a92212cd69b2d436d20e2ff8953c99744d2413448e9a9e79063f6",
        }
        for name, digest in assets.items():
            self.assertIn(f"(reference/{name})", design)
            self.assertEqual(hashlib.sha256((render.DOCS / "reference" / name).read_bytes()).hexdigest(), digest, name)
