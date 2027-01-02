# SPDX-License-Identifier: MIT
"""Offline manager parity, rotation, bounded input and privacy tests."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools import v3mf_error_log as logs

EVENT = ("[12:34:56][jomini_script_system.cpp:301]: Script system error!\r\n"
         "  Error: invalid scope for 甲\r\n  Script location: events/含 空格.txt:128\r\n")


class TestOfflineErrors(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="离线 测试 ")
        self.addCleanup(tmp.cleanup)
        self.logs = Path(tmp.name) / "logs"
        self.logs.mkdir()
        self.active = self.logs / "error.log"

    def cli(self, *args, expected=0):
        p = subprocess.run([sys.executable, "-B", "-X", "utf8", str(ROOT / "tools/v3mf_manager.py"),
                            "script-errors", *args], capture_output=True, encoding="utf8", check=False)
        self.assertEqual(p.returncode, expected, p.stderr)
        self.assertNotIn(str(self.logs), p.stderr)
        return p.stdout

    def test_rotations_and_grouping(self):
        for i in range(1, 6):
            (self.logs / f"error.{i}.log").write_bytes(EVENT.replace("12:", f"0{6-i}:").encode("utf-8-sig"))
        (self.logs / "error.6.log").write_text(EVENT, encoding="utf8")
        self.active.write_bytes((EVENT * 9995 + "[12:35:00][x.cpp:9]: [v3perf log_filter] suppressed=500 dup(s)\n"
                                 "[12:36:00][lexer.cpp:5]: File 'common/x.txt', near line: 19").encode())
        result = json.loads(self.cli("--user-dir", self.logs.parent))
        self.assertEqual((result["segments"], result["records"], result["distinct"]), (6, 10001, 2))
        self.assertEqual(result["filter_summaries"], 1)
        self.assertTrue(result["full_at_start"])
        e, last = result["entries"]
        self.assertEqual((e["count"], e["line"], e["first"], e["last"]), (10000, 128, "01:34:56", "12:34:56"))
        self.assertEqual((e["type"], e["path"], e["reason"]), ("作用域 Scope", "events/F1.txt", "invalid_scope"))
        self.assertEqual(last["line"], 19)
        self.assertEqual(json.loads(self.cli("--log", self.active))["records"], 9996)

    def test_opaque_paths_and_local_details(self):
        self.active.write_text(
            EVENT + "[13:00:00][Private.cpp:88]: C:\\Users\\Private\\save.v3 192.0.2.1 example@invalid.test\n"
            "[13:00:01][lexer.cpp:2]: common/../Private.txt:4\n"
            "[13:00:02][pdx_localize.cpp:5]: Duplicate localization key 'Private' in both "
            "'localization/a.yml' and 'localization/b.yml'.\n"
            "[13:00:03][pdx_localize.cpp:5]: Duplicate localization key 'Private2' in both "
            "'localization/b.yml:7' and 'localization/a.yml'.\n", encoding="utf8")
        observed = logs.analyze(self.logs, local=True)
        self.assertIn("含 空格", observed.local_details[1][0])
        self.assertIn("Private", observed.local_details[2][2])
        self.assertFalse(logs.analyze(self.logs).local_details)
        rows = observed.entries
        self.assertEqual(rows[1]["line"], 0)
        self.assertEqual(rows[2]["path"], "-")
        self.assertEqual((rows[4]["path"], rows[4]["line"]), (rows[3]["other_path"], 7))
        for fmt in ("json", "markdown"):
            out = observed.render(fmt)
            for secret in ("Private", "Users", "含 空格", "192.0.", "invalid.test", "/a.yml", "save.v3"):
                self.assertNotIn(secret, out)

    def test_damage_and_capacity(self):
        (self.logs / "error.3.log").write_bytes(b"lost prefix\n[13:00:01][x.cpp:1]: \xff\n")
        self.active.write_bytes(b"[13:00:00] " + b"x" * 75000 + b"\n" + EVENT.encode() +
                                b"[00:00:01] another\n" + EVENT.encode())
        with mock.patch.object(logs, "MAX_ENTRIES", 2):
            report = logs.analyze(self.logs)
        self.assertEqual((report.summary["gaps"], report.summary["invalid"], report.summary["repaired"]), (2, 2, 1))
        self.assertEqual((report.summary["untracked"], report.entries[0]["count"]), (1, 2))
        with mock.patch.object(logs, "MAX_INPUT", 100):
            with self.assertRaises(ValueError):
                logs.analyze(self.logs)

    def test_no_overwrite_and_missing_input(self):
        self.cli("--logs-dir", self.logs, expected=1)
        self.active.write_text(EVENT, encoding="utf8")
        before = self.active.read_bytes()
        self.cli("--log", self.active, "--report", self.active, expected=1)
        self.assertEqual(self.active.read_bytes(), before)
        report = self.logs.parent / "脱敏报告.md"
        md = self.cli("--logs-dir", self.logs, "--report", report, "--format", "markdown")
        self.assertEqual(md, report.read_text("utf8"))
        self.assertIn("invalid_scope", md)
        self.cli("--log", report, expected=1)
        self.cli("--log", self.logs / "missing.log", expected=1)

    def test_rotation_during_read(self):
        self.active.write_text(EVENT, encoding="utf8")
        segments = logs._segments(self.logs, False)
        with mock.patch.object(logs, "_segments", side_effect=[segments, []]):
            with self.assertRaisesRegex(ValueError, "轮转"):
                logs.analyze(self.logs)

    def test_no_hardlink(self):
        self.active.write_text(EVENT, encoding="utf8")
        (self.logs / "error.1.log").hardlink_to(self.active)
        with self.assertRaises(ValueError):
            logs.analyze(self.logs)


if __name__ == "__main__":
    unittest.main()
