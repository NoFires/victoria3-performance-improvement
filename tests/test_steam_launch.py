import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STEAM_DIR = ROOT / "src/launcher/steam"
SCRIPT = STEAM_DIR / "setup_steam_launch.ps1"
CMD_FILE = STEAM_DIR / "设置Steam一键启动.cmd"
CMD_FILE_EN = STEAM_DIR / "Setup_Steam_Launch.cmd"
STEAM_ID64_BASE = 76561197960265728


def _shell() -> str:
    return shutil.which("powershell.exe") or shutil.which("pwsh") or "powershell.exe"


def _escape_vdf(text: str) -> str:
    return text.replace("\\", "\\\\").replace('"', '\\"')


def _make_steam(root: Path, accounts: list[tuple[int, str, str, int]],
                localconfigs: dict[int, str]) -> None:
    cfg_dir = root / "config"
    cfg_dir.mkdir(parents=True, exist_ok=True)
    users_lines = ['"users"', "{"]
    for id3, acct, persona, recent in accounts:
        id64 = STEAM_ID64_BASE + id3
        users_lines += [
            f'\t"{id64}"',
            "\t{",
            f'\t\t"AccountName"\t\t"{_escape_vdf(acct)}"',
            f'\t\t"PersonaName"\t\t"{_escape_vdf(persona)}"',
            f'\t\t"MostRecent"\t\t"{recent}"',
            '\t\t"Timestamp"\t\t"1700000000"',
            "\t}",
        ]
    users_lines.append("}")
    (cfg_dir / "loginusers.vdf").write_text("\r\n".join(users_lines) + "\r\n", encoding="utf-8")

    for id3, content in localconfigs.items():
        ud = root / "userdata" / str(id3) / "config"
        ud.mkdir(parents=True, exist_ok=True)
        (ud / "localconfig.vdf").write_bytes(content.encode("utf-8"))


def _run(args: list[str]) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [_shell(), "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(SCRIPT), *args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=30,
    )


def _sample_vdf(apps_inner: str, newline: str = "\r\n") -> str:
    return newline.join([
        '"UserLocalConfigStore"',
        "{",
        '\t"Software"',
        "\t{",
        '\t\t"Valve"',
        "\t\t{",
        '\t\t\t"Steam"',
        "\t\t\t{",
        '\t\t\t\t"apps"',
        "\t\t\t\t{",
        '\t\t\t\t\t"281990"',
        "\t\t\t\t\t{",
        '\t\t\t\t\t\t"LaunchOptions"\t\t"-other_game"',
        "\t\t\t\t\t}",
        apps_inner,
        "\t\t\t\t}",
        "\t\t\t}",
        "\t\t}",
        "\t}",
        "}",
    ]) + newline


class SteamLaunchSetupTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = Path(tempfile.mkdtemp(prefix="v3_steam_launch_test_"))
        self.steam = self.tmp / "Steam"
        self.play_dir = self.tmp / "游戏 目录 (1)" / "V3Performance"
        self.play_dir.mkdir(parents=True)
        self.play_exe = self.play_dir / "Play.exe"
        self.play_exe.write_bytes(b"MZ")
        self.play_exe = self.play_exe.resolve()

    def tearDown(self) -> None:
        shutil.rmtree(self.tmp, ignore_errors=True)

    def test_cmd_wrapper_exists_and_uses_chcp_65001(self) -> None:
        raw_zh = CMD_FILE.read_text(encoding="utf-8")
        self.assertIn("chcp 65001", raw_zh)
        self.assertIn("setup_steam_launch.ps1", raw_zh)
        self.assertIn("-Lang zh", raw_zh)
        self.assertIn("pause", raw_zh)

        raw_en = CMD_FILE_EN.read_text(encoding="utf-8")
        self.assertIn("chcp 65001", raw_en)
        self.assertIn("setup_steam_launch.ps1", raw_en)
        self.assertIn("-Lang en", raw_en)
        self.assertIn("pause", raw_en)

    def test_bilingual_lang_zh_en_and_auto(self) -> None:
        id3 = 808
        orig = _sample_vdf('\t\t\t\t\t"529340"\r\n\t\t\t\t\t{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"-dbg"\r\n\t\t\t\t\t}')
        _make_steam(self.steam, [(id3, "judy", "Judy", 1)], {id3: orig})

        r_en = _run(["-Action", "status", "-Lang", "en", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
        self.assertEqual(r_en.returncode, 0, r_en.stdout + r_en.stderr)
        self.assertIn("Steam directory:", r_en.stdout)
        self.assertIn("Current LaunchOptions:", r_en.stdout)
        self.assertIn("STATUS=not_installed", r_en.stdout)

        r_zh = _run(["-Action", "status", "-Lang", "zh", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
        self.assertEqual(r_zh.returncode, 0, r_zh.stdout + r_zh.stderr)
        self.assertIn("Steam 目录：", r_zh.stdout)
        self.assertIn("当前 LaunchOptions：", r_zh.stdout)
        self.assertIn("STATUS=not_installed", r_zh.stdout)

        r_en_inst = _run(["-Action", "install", "-Lang", "en", "-SteamRoot", str(self.steam),
                          "-PlayExe", str(self.play_exe), "-SkipSteamCheck"])
        self.assertEqual(r_en_inst.returncode, 0, r_en_inst.stdout + r_en_inst.stderr)
        self.assertIn("Successfully configured Victoria 3", r_en_inst.stdout)
        self.assertIn("BEFORE --", r_en_inst.stdout)

        # -Lang auto follows CurrentUICulture cleanly without crashing.
        r_auto = _run(["-Action", "status", "-Lang", "auto", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
        self.assertEqual(r_auto.returncode, 0, r_auto.stdout + r_auto.stderr)
        self.assertIn("STATUS=installed", r_auto.stdout)

        # Verify cmd wrappers end-to-end (feed newline for pause).
        cmd_zh_res = subprocess.run(
            ["cmd.exe", "/c", str(CMD_FILE), "-Action", "status",
             "-SteamRoot", str(self.steam), "-SkipSteamCheck"],
            input="\n", capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
        )
        self.assertEqual(cmd_zh_res.returncode, 0, cmd_zh_res.stdout + cmd_zh_res.stderr)
        self.assertIn("Steam 目录：", cmd_zh_res.stdout)

        cmd_en_res = subprocess.run(
            ["cmd.exe", "/c", str(CMD_FILE_EN), "-Action", "status",
             "-SteamRoot", str(self.steam), "-SkipSteamCheck"],
            input="\n", capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
        )
        self.assertEqual(cmd_en_res.returncode, 0, cmd_en_res.stdout + cmd_en_res.stderr)
        self.assertIn("Steam directory:", cmd_en_res.stdout)

    def test_utf8_output_under_no_window_and_bom_input_stripped(self) -> None:
        id3 = 919
        orig = _sample_vdf('\t\t\t\t\t"529340"\r\n\t\t\t\t\t{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"-bom"\r\n\t\t\t\t\t}')
        _make_steam(self.steam, [(id3, "kate", "Kate", 1)], {id3: orig})
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"
        # Prepend UTF-8 BOM to input localconfig.vdf; write-back must strip it cleanly.
        cfg.write_bytes(b"\xef\xbb\xbf" + orig.encode("utf-8"))

        creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
        r_no_win = subprocess.run(
            [_shell(), "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(SCRIPT),
             "-Action", "status", "-Lang", "zh", "-SteamRoot", str(self.steam), "-SkipSteamCheck"],
            capture_output=True, text=True, encoding="utf-8", errors="strict",
            creationflags=creationflags, timeout=30,
        )
        self.assertEqual(r_no_win.returncode, 0, r_no_win.stdout + r_no_win.stderr)
        self.assertIn("Steam 目录：", r_no_win.stdout)

        r_inst = _run(["-Action", "install", "-Lang", "en", "-SteamRoot", str(self.steam),
                       "-PlayExe", str(self.play_exe), "-SkipSteamCheck"])
        self.assertEqual(r_inst.returncode, 0, r_inst.stdout + r_inst.stderr)
        self.assertFalse(cfg.read_bytes().startswith(b"\xef\xbb\xbf"))

    def test_single_account_install_idempotent_status_uninstall(self) -> None:
        id3 = 12345
        orig = _sample_vdf(
            '\t\t\t\t\t"529340"\r\n\t\t\t\t\t{\r\n\t\t\t\t\t\t"LastPlayed"\t\t"1700000001"\r\n'
            '\t\t\t\t\t\t"LaunchOptions"\t\t"-debug_mode -name \\"My Profile\\""\r\n\t\t\t\t\t}'
        )
        _make_steam(self.steam, [(id3, "alice", "Alice", 1)], {id3: orig})
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"
        bak = Path(str(cfg) + ".v3perf.bak")

        r1 = _run(["-Action", "install", "-SteamRoot", str(self.steam),
                   "-PlayExe", str(self.play_exe), "-SkipSteamCheck"])
        self.assertEqual(r1.returncode, 0, r1.stdout + r1.stderr)
        self.assertTrue(bak.is_file())
        self.assertEqual(bak.read_bytes(), orig.encode("utf-8"))
        # Must write UTF-8 WITHOUT BOM.
        raw_after = cfg.read_bytes()
        self.assertFalse(raw_after.startswith(b"\xef\xbb\xbf"))
        text_after = raw_after.decode("utf-8")
        self.assertIn('"-other_game"', text_after)
        self.assertIn('"LastPlayed"\t\t"1700000001"', text_after)
        esc_play = _escape_vdf(str(self.play_exe))
        expected_opt = f'\\"{esc_play}\\" --steam-wrap -- %command% -debug_mode -name \\"My Profile\\"'
        self.assertIn(expected_opt, text_after)

        # Idempotent re-install does not double-wrap or overwrite original backup.
        r2 = _run(["-Action", "install", "-SteamRoot", str(self.steam),
                   "-PlayExe", str(self.play_exe), "-SkipSteamCheck"])
        self.assertEqual(r2.returncode, 0, r2.stdout + r2.stderr)
        self.assertEqual(cfg.read_bytes(), raw_after)
        self.assertEqual(bak.read_bytes(), orig.encode("utf-8"))

        # Status reports installed.
        rs = _run(["-Action", "status", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
        self.assertEqual(rs.returncode, 0, rs.stdout + rs.stderr)
        self.assertIn("STATUS=installed", rs.stdout)

        # Uninstall cleanly restores original LaunchOptions (incl. escaped quotes) and keeps other games.
        ru = _run(["-Action", "uninstall", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
        self.assertEqual(ru.returncode, 0, ru.stdout + ru.stderr)
        restored = cfg.read_text(encoding="utf-8")
        self.assertNotIn("--steam-wrap", restored)
        self.assertIn('"LaunchOptions"\t\t"-debug_mode -name \\"My Profile\\""', restored)
        self.assertIn('"-other_game"', restored)

        rs2 = _run(["-Action", "status", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
        self.assertIn("STATUS=not_installed", rs2.stdout)

    def test_missing_529340_block_and_empty_restore(self) -> None:
        id3 = 54321
        orig = _sample_vdf("", newline="\n")
        _make_steam(self.steam, [(id3, "bob", "Bob", 1)], {id3: orig})
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"

        r = _run(["-Action", "install", "-SteamRoot", str(self.steam),
                  "-PlayExe", str(self.play_exe), "-SkipSteamCheck"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        after = cfg.read_text(encoding="utf-8")
        self.assertIn('"529340"', after)
        self.assertIn('"-other_game"', after)
        self.assertIn("--steam-wrap -- %command%", after)
        # No blank tab-only lines introduced before closing braces.
        self.assertEqual([ln for ln in after.splitlines() if ln and not ln.strip()], [])

        ru = _run(["-Action", "uninstall", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
        self.assertEqual(ru.returncode, 0, ru.stdout + ru.stderr)
        uninstalled = cfg.read_text(encoding="utf-8")
        self.assertIn('"LaunchOptions"\t\t""', uninstalled)
        self.assertIn('"-other_game"', uninstalled)

    def test_missing_apps_subtree_created_safely(self) -> None:
        id3 = 777
        orig = (
            '"UserLocalConfigStore"\r\n{\r\n\t"Software"\r\n\t{\r\n'
            '\t\t"Valve"\r\n\t\t{\r\n\t\t\t"Steam"\r\n\t\t\t{\r\n'
            '\t\t\t\t"RunningAppID"\t\t"0"\r\n\t\t\t}\r\n\t\t}\r\n\t}\r\n}\r\n'
        )
        _make_steam(self.steam, [(id3, "carol", "Carol", 1)], {id3: orig})
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"

        r = _run(["-Action", "install", "-SteamRoot", str(self.steam),
                  "-PlayExe", str(self.play_exe), "-SkipSteamCheck"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        after = cfg.read_text(encoding="utf-8")
        self.assertIn('"RunningAppID"\t\t"0"', after)
        self.assertIn('"apps"', after)
        self.assertIn('"529340"', after)
        self.assertIn("--steam-wrap -- %command%", after)

    def test_multi_account_most_recent_and_explicit_id3(self) -> None:
        orig1 = _sample_vdf('\t\t\t\t\t"529340"\r\n\t\t\t\t\t{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"-a1"\r\n\t\t\t\t\t}')
        orig2 = _sample_vdf('\t\t\t\t\t"529340"\r\n\t\t\t\t\t{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"-a2"\r\n\t\t\t\t\t}')
        _make_steam(
            self.steam,
            [(101, "acct1", "Player1", 0), (202, "acct2", "Player2", 1)],
            {101: orig1, 202: orig2},
        )
        cfg1 = self.steam / "userdata" / "101" / "config" / "localconfig.vdf"
        cfg2 = self.steam / "userdata" / "202" / "config" / "localconfig.vdf"

        # Without -SteamId3, picks MostRecent=1 (202) and leaves 101 untouched.
        r = _run(["-Action", "install", "-SteamRoot", str(self.steam),
                  "-PlayExe", str(self.play_exe), "-SkipSteamCheck"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertEqual(cfg1.read_bytes(), orig1.encode("utf-8"))
        self.assertIn("--steam-wrap -- %command% -a2", cfg2.read_text(encoding="utf-8"))

        # With explicit -SteamId3 101, targets 101.
        r2 = _run(["-Action", "install", "-SteamRoot", str(self.steam),
                   "-PlayExe", str(self.play_exe), "-SteamId3", "101", "-SkipSteamCheck"])
        self.assertEqual(r2.returncode, 0, r2.stdout + r2.stderr)
        self.assertIn("--steam-wrap -- %command% -a1", cfg1.read_text(encoding="utf-8"))

    def test_refuses_corrupt_vdf_and_preserves_other_sections_with_launch_options(self) -> None:
        id3 = 909
        bad = '"UserLocalConfigStore"\n{\n\t"unclosed"\n'
        _make_steam(self.steam, [(id3, "dave", "Dave", 1)], {id3: bad})
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"
        r = _run(["-Action", "install", "-SteamRoot", str(self.steam),
                  "-PlayExe", str(self.play_exe), "-SkipSteamCheck"])
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(cfg.read_text(encoding="utf-8"), bad)

    def test_refuses_write_when_steam_running(self) -> None:
        # Check live steam.exe refusal without killing any user process: use pwsh stub function or
        # confirm the live check refuses safely only if steam.exe is actually running; always verify
        # via mocked Get-Process inside a one-line wrapper script in temp dir.
        id3 = 303
        orig = _sample_vdf('\t\t\t\t\t"529340"\r\n\t\t\t\t\t{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"-keep"\r\n\t\t\t\t\t}')
        _make_steam(self.steam, [(id3, "eve", "Eve", 1)], {id3: orig})
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"
        harness = self.tmp / "mock_steam_running.ps1"
        harness.write_text(
            "function Get-Process { param($Name, $ErrorAction) "
            "if ($Name -eq 'steam') { return @([pscustomobject]@{ Id = 99999; ProcessName = 'steam' }) } "
            "return @() }\n"
            f"& '{str(SCRIPT).replace(chr(39), chr(39)*2)}' "
            f"-Action install -SteamRoot '{str(self.steam).replace(chr(39), chr(39)*2)}' "
            f"-PlayExe '{str(self.play_exe).replace(chr(39), chr(39)*2)}'\n"
            "exit $LASTEXITCODE\n",
            encoding="utf-8-sig",
        )
        r = subprocess.run(
            [_shell(), "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(harness)],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
        )
        self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
        self.assertEqual(cfg.read_bytes(), orig.encode("utf-8"))
        self.assertFalse(Path(str(cfg) + ".v3perf.bak").exists())

    def test_comments_conditions_and_non_target_launch_options(self) -> None:
        id3 = 505
        orig = (
            '"UserLocalConfigStore"\r\n{\r\n'
            '\t// comment with "quotes" and {braces}\r\n'
            '\t"OtherRoot"\r\n\t{\r\n\t\t"LaunchOptions"\t\t"-do_not_touch"\r\n\t}\r\n'
            '\t"Software"\r\n\t{\r\n\t\t"Valve"\r\n\t\t{\r\n\t\t\t"Steam"\r\n\t\t\t{\r\n'
            '\t\t\t\t"apps"\r\n\t\t\t\t{\r\n\t\t\t\t\t"529340"\r\n\t\t\t\t\t{\r\n'
            '\t\t\t\t\t\t"LaunchOptions"\t\t"-keep_me" [$WINDOWS]\r\n'
            '\t\t\t\t\t}\r\n\t\t\t\t}\r\n\t\t\t}\r\n\t\t}\r\n\t}\r\n}\r\n'
        )
        _make_steam(self.steam, [(id3, "grace", "Grace", 1)], {id3: orig})
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"
        r = _run(["-Action", "install", "-SteamRoot", str(self.steam),
                  "-PlayExe", str(self.play_exe), "-SkipSteamCheck"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        after = cfg.read_text(encoding="utf-8")
        self.assertIn('// comment with "quotes" and {braces}', after)
        self.assertIn('"-do_not_touch"', after)
        self.assertIn("[$WINDOWS]", after)
        self.assertIn("--steam-wrap -- %command% -keep_me", after)

    def test_existing_percent_command_preserved(self) -> None:
        id3 = 404
        orig = _sample_vdf(
            '\t\t\t\t\t"529340"\r\n\t\t\t\t\t{\r\n'
            '\t\t\t\t\t\t"LaunchOptions"\t\t"\\"OtherTool.exe\\" --flag %command% -debug_mode"\r\n\t\t\t\t\t}'
        )
        _make_steam(self.steam, [(id3, "frank", "Frank", 1)], {id3: orig})
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"

        r = _run(["-Action", "install", "-SteamRoot", str(self.steam),
                  "-PlayExe", str(self.play_exe), "-SkipSteamCheck"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        esc_play = _escape_vdf(str(self.play_exe))
        self.assertIn(
            f'\\"{esc_play}\\" --steam-wrap -- \\"OtherTool.exe\\" --flag %command% -debug_mode',
            cfg.read_text(encoding="utf-8"),
        )

        ru = _run(["-Action", "uninstall", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
        self.assertEqual(ru.returncode, 0, ru.stdout + ru.stderr)
        self.assertIn('"LaunchOptions"\t\t"\\"OtherTool.exe\\" --flag %command% -debug_mode"',
                      cfg.read_text(encoding="utf-8"))

    def test_no_update_flag_both_positions_preserved_and_uninstalled(self) -> None:
        id3 = 606
        esc_play = _escape_vdf(str(self.play_exe))
        for opt_body in (
            f'\\"{esc_play}\\" --no-update --steam-wrap -- %command% -debug_mode',
            f'\\"{esc_play}\\" --steam-wrap --no-update -- %command% -debug_mode',
            f'\\"{esc_play}\\" -no-update --steam-wrap -- %command% -debug_mode',
            f'\\"{esc_play}\\" -steam-wrap -no-update -- %command% -debug_mode',
        ):
            orig = _sample_vdf(
                f'\t\t\t\t\t"529340"\r\n\t\t\t\t\t{{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"{opt_body}"\r\n\t\t\t\t\t}}'
            )
            _make_steam(self.steam, [(id3, "heidi", "Heidi", 1)], {id3: orig})
            cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"

            rs = _run(["-Action", "status", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
            self.assertEqual(rs.returncode, 0, rs.stdout + rs.stderr)
            self.assertIn("STATUS=installed", rs.stdout)

            # Re-install must NOT double-wrap or drop --no-update.
            ri = _run(["-Action", "install", "-SteamRoot", str(self.steam),
                       "-PlayExe", str(self.play_exe), "-SkipSteamCheck"])
            self.assertEqual(ri.returncode, 0, ri.stdout + ri.stderr)
            after = cfg.read_text(encoding="utf-8")
            self.assertEqual(after.count("--steam-wrap"), 1, after)
            self.assertIn("--no-update --steam-wrap -- %command% -debug_mode", after)

            ru = _run(["-Action", "uninstall", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
            self.assertEqual(ru.returncode, 0, ru.stdout + ru.stderr)
            restored = cfg.read_text(encoding="utf-8")
            self.assertNotIn("--steam-wrap", restored)
            self.assertNotIn("--no-update", restored)
            self.assertIn('"LaunchOptions"\t\t"-debug_mode"', restored)

    def test_missing_play_exe_fails_before_steam_check(self) -> None:
        id3 = 707
        orig = _sample_vdf('\t\t\t\t\t"529340"\r\n\t\t\t\t\t{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"-keep"\r\n\t\t\t\t\t}')
        _make_steam(self.steam, [(id3, "ivan", "Ivan", 1)], {id3: orig})
        missing = self.tmp / "nonexistent" / "Play.exe"
        harness = self.tmp / "mock_steam_fail_fast.ps1"
        harness.write_text(
            "function Get-Process { param($Name, $ErrorAction) "
            "if ($Name -eq 'steam') { throw 'SHOULD_NOT_CHECK_STEAM_BEFORE_PLAY_EXE' } return @() }\n"
            f"& '{str(SCRIPT).replace(chr(39), chr(39)*2)}' "
            f"-Action install -SteamRoot '{str(self.steam).replace(chr(39), chr(39)*2)}' "
            f"-PlayExe '{str(missing).replace(chr(39), chr(39)*2)}'\n"
            "exit $LASTEXITCODE\n",
            encoding="utf-8-sig",
        )
        r = subprocess.run(
            [_shell(), "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(harness)],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
        )
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertNotIn("SHOULD_NOT_CHECK_STEAM_BEFORE_PLAY_EXE", r.stdout + r.stderr)

    def test_auto_discover_v3modframework_play_exe_and_dynamic_tip(self) -> None:
        id3 = 811
        orig = _sample_vdf('\t\t\t\t\t"529340"\r\n\t\t\t\t\t{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"-v3mf"\r\n\t\t\t\t\t}')
        _make_steam(self.steam, [(id3, "liam", "Liam", 1)], {id3: orig})
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"

        # 1. Discover V3ModFramework\Play.exe under primary Steam root (without passing -PlayExe).
        fw_play = self.steam / "steamapps" / "common" / "Victoria 3" / "binaries" / "V3ModFramework" / "Play.exe"
        fw_play.parent.mkdir(parents=True, exist_ok=True)
        fw_play.write_bytes(b"MZ")
        fw_play = fw_play.resolve()

        standalone_script = self.tmp / "isolated_tool" / "setup_steam_launch.ps1"
        standalone_script.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(SCRIPT, standalone_script)

        r = subprocess.run(
            [_shell(), "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(standalone_script),
             "-Action", "install", "-Lang", "en", "-SteamRoot", str(self.steam), "-SkipSteamCheck"],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
        )
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("V3ModFramework\\update_config.txt", r.stdout)
        self.assertNotIn("V3Performance\\update_config.txt", r.stdout)
        self.assertIn(_escape_vdf(str(fw_play)), cfg.read_text(encoding="utf-8"))

        # 2. Discover V3ModFramework\Play.exe from a secondary library in libraryfolders.vdf.
        fw_play.unlink()
        lib2 = self.tmp / "SteamLib2"
        lib2_play = lib2 / "steamapps" / "common" / "Victoria 3" / "binaries" / "V3ModFramework" / "Play.exe"
        lib2_play.parent.mkdir(parents=True, exist_ok=True)
        lib2_play.write_bytes(b"MZ")
        lib2_play = lib2_play.resolve()
        lib_vdf = self.steam / "steamapps" / "libraryfolders.vdf"
        lib_vdf.parent.mkdir(parents=True, exist_ok=True)
        lib_vdf.write_text(
            '"libraryfolders"\r\n{\r\n\t"1"\r\n\t{\r\n'
            f'\t\t"path"\t\t"{_escape_vdf(str(lib2))}"\r\n'
            '\t}\r\n}\r\n',
            encoding="utf-8",
        )
        r2 = subprocess.run(
            [_shell(), "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(standalone_script),
             "-Action", "install", "-Lang", "zh", "-SteamRoot", str(self.steam), "-SkipSteamCheck"],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
        )
        self.assertEqual(r2.returncode, 0, r2.stdout + r2.stderr)
        self.assertIn("V3ModFramework\\update_config.txt", r2.stdout)
        self.assertIn(_escape_vdf(str(lib2_play)), cfg.read_text(encoding="utf-8"))

        # 3. Uninstall copy has no hardcoded V3Performance wording.
        ru = _run(["-Action", "uninstall", "-Lang", "en", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
        self.assertEqual(ru.returncode, 0, ru.stdout + ru.stderr)
        self.assertNotIn("V3Performance", ru.stdout)

    def test_only_if_current_matches_guards_unwrapped_mismatch_and_switches_match(self) -> None:
        id3 = 822
        new_dir = self.tmp / "游戏 目录 (1)" / "V3ModFramework"
        new_dir.mkdir(parents=True, exist_ok=True)
        new_play = (new_dir / "Play.exe")
        new_play.write_bytes(b"MZ")
        new_play = new_play.resolve()
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"
        snap = self.tmp / "snaps" / "before_switch.vdf"

        # Case A: Player never enabled Steam wrapper -> must NOT write VDF or create backup/snapshot.
        unwrapped = _sample_vdf('\t\t\t\t\t"529340"\r\n\t\t\t\t\t{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"-debug_mode"\r\n\t\t\t\t\t}')
        _make_steam(self.steam, [(id3, "mia", "Mia", 1)], {id3: unwrapped})
        r_skip = _run([
            "-Action", "install", "-SteamRoot", str(self.steam),
            "-OnlyIfCurrentMatches", str(self.play_exe),
            "-PlayExe", str(new_play), "-SnapshotPath", str(snap), "-SkipSteamCheck",
        ])
        self.assertEqual(r_skip.returncode, 0, r_skip.stdout + r_skip.stderr)
        self.assertIn("SKIPPED=not_installed", r_skip.stdout)
        self.assertEqual(cfg.read_bytes(), unwrapped.encode("utf-8"))
        self.assertFalse(Path(str(cfg) + ".v3perf.bak").exists())
        self.assertFalse(snap.exists())

        # Case B: Wrapper points to a different Play.exe -> must NOT overwrite.
        other_play = self.tmp / "OtherInstall" / "V3Performance" / "Play.exe"
        other_play.parent.mkdir(parents=True, exist_ok=True)
        other_play.write_bytes(b"MZ")
        other_launch = f'"{other_play.resolve()}" --steam-wrap -- %command% -other'
        mismatched = _sample_vdf(
            f'\t\t\t\t\t"529340"\r\n\t\t\t\t\t{{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"{_escape_vdf(other_launch)}"\r\n\t\t\t\t\t}}'
        )
        _make_steam(self.steam, [(id3, "mia", "Mia", 1)], {id3: mismatched})
        r_mis = _run([
            "-Action", "install", "-SteamRoot", str(self.steam),
            "-OnlyIfCurrentMatches", str(self.play_exe),
            "-PlayExe", str(new_play), "-SnapshotPath", str(snap), "-SkipSteamCheck",
        ])
        self.assertEqual(r_mis.returncode, 0, r_mis.stdout + r_mis.stderr)
        self.assertIn("SKIPPED=mismatch", r_mis.stdout)
        self.assertEqual(cfg.read_bytes(), mismatched.encode("utf-8"))
        self.assertFalse(snap.exists())

        # Case C: Wrapper matches old Play.exe (case/slash normalized) -> switches cleanly & writes snapshot.
        matched_launch = f'"{self.play_exe}" --no-update --steam-wrap -- %command% -debug_mode'
        matched = _sample_vdf(
            f'\t\t\t\t\t"529340"\r\n\t\t\t\t\t{{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"{_escape_vdf(matched_launch)}"\r\n\t\t\t\t\t}}'
        )
        _make_steam(self.steam, [(id3, "mia", "Mia", 1)], {id3: matched})
        r_ok = _run([
            "-Action", "install", "-SteamRoot", str(self.steam),
            "-OnlyIfCurrentMatches", str(self.play_exe).replace("\\", "/").upper(),
            "-PlayExe", str(new_play), "-SnapshotPath", str(snap), "-SkipSteamCheck",
        ])
        self.assertEqual(r_ok.returncode, 0, r_ok.stdout + r_ok.stderr)
        self.assertIn(f"SNAPSHOT={snap.resolve()}", r_ok.stdout)
        self.assertTrue(snap.is_file())
        self.assertEqual(snap.read_bytes(), matched.encode("utf-8"))
        after_text = cfg.read_text(encoding="utf-8")
        self.assertIn(_escape_vdf(f'"{new_play}" --no-update --steam-wrap -- %command% -debug_mode'), after_text)
        self.assertEqual(after_text.count("--steam-wrap"), 1)

        # Case D: Idempotent re-run when already switched to new_play.
        raw_after = cfg.read_bytes()
        r_idem = _run([
            "-Action", "install", "-SteamRoot", str(self.steam),
            "-OnlyIfCurrentMatches", str(self.play_exe),
            "-PlayExe", str(new_play), "-SnapshotPath", str(snap), "-SkipSteamCheck",
        ])
        self.assertEqual(r_idem.returncode, 0, r_idem.stdout + r_idem.stderr)
        self.assertEqual(cfg.read_bytes(), raw_after)

    def test_snapshot_atomic_rollback_and_guards(self) -> None:
        id3 = 833
        new_play = self.tmp / "V3ModFramework" / "Play.exe"
        new_play.parent.mkdir(parents=True, exist_ok=True)
        new_play.write_bytes(b"MZ")
        new_play = new_play.resolve()

        old_launch = f'"{self.play_exe}" --steam-wrap -- %command% -keep_arg'
        orig = _sample_vdf(
            f'\t\t\t\t\t"529340"\r\n\t\t\t\t\t{{\r\n\t\t\t\t\t\t"LaunchOptions"\t\t"{_escape_vdf(old_launch)}"\r\n\t\t\t\t\t}}'
        )
        _make_steam(self.steam, [(id3, "noah", "Noah", 1)], {id3: orig})
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"
        snap = self.tmp / "rollback_snap.vdf"

        # Switch and then roll back via explicit -SnapshotPath.
        ri = _run([
            "-Action", "install", "-SteamRoot", str(self.steam),
            "-OnlyIfCurrentMatches", str(self.play_exe),
            "-PlayExe", str(new_play), "-SnapshotPath", str(snap), "-SkipSteamCheck",
        ])
        self.assertEqual(ri.returncode, 0, ri.stdout + ri.stderr)
        self.assertIn(_escape_vdf(str(new_play)), cfg.read_text(encoding="utf-8"))

        # Steam running must block rollback with exit code 2 and leave VDF untouched.
        switched_bytes = cfg.read_bytes()
        harness = self.tmp / "mock_steam_rollback.ps1"
        harness.write_text(
            "function Get-Process { param($Name, $ErrorAction) "
            "if ($Name -eq 'steam') { return @([pscustomobject]@{ Id = 99999; ProcessName = 'steam' }) } "
            "return @() }\n"
            f"& '{str(SCRIPT).replace(chr(39), chr(39)*2)}' "
            f"-Action rollback -SteamRoot '{str(self.steam).replace(chr(39), chr(39)*2)}' "
            f"-SnapshotPath '{str(snap).replace(chr(39), chr(39)*2)}'\n"
            "exit $LASTEXITCODE\n",
            encoding="utf-8-sig",
        )
        r_run = subprocess.run(
            [_shell(), "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(harness)],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30,
        )
        self.assertEqual(r_run.returncode, 2, r_run.stdout + r_run.stderr)
        self.assertEqual(cfg.read_bytes(), switched_bytes)

        # Corrupt snapshot must be rejected without modifying localconfig.vdf.
        bad_snap = self.tmp / "corrupt.vdf"
        bad_snap.write_text('"UserLocalConfigStore"\n{\n\t"broken"\n', encoding="utf-8")
        r_bad = _run([
            "-Action", "rollback", "-SteamRoot", str(self.steam),
            "-SnapshotPath", str(bad_snap), "-SkipSteamCheck",
        ])
        self.assertEqual(r_bad.returncode, 1, r_bad.stdout + r_bad.stderr)
        self.assertEqual(cfg.read_bytes(), switched_bytes)

        # Missing snapshot must fail cleanly.
        r_miss = _run([
            "-Action", "rollback", "-SteamRoot", str(self.steam),
            "-SnapshotPath", str(self.tmp / "missing.vdf"), "-SkipSteamCheck",
        ])
        self.assertEqual(r_miss.returncode, 1, r_miss.stdout + r_miss.stderr)
        self.assertEqual(cfg.read_bytes(), switched_bytes)

        # Valid snapshot restores byte-for-byte original VDF.
        r_rb = _run([
            "-Action", "rollback", "-SteamRoot", str(self.steam),
            "-SnapshotPath", str(snap), "-SkipSteamCheck",
        ])
        self.assertEqual(r_rb.returncode, 0, r_rb.stdout + r_rb.stderr)
        self.assertIn("ROLLED_BACK=", r_rb.stdout)
        self.assertEqual(cfg.read_bytes(), orig.encode("utf-8"))

        # Default snapshot path (.v3switch.snap) works and cleans itself up on rollback.
        r_def = _run([
            "-Action", "install", "-SteamRoot", str(self.steam),
            "-PlayExe", str(new_play), "-SkipSteamCheck",
        ])
        self.assertEqual(r_def.returncode, 0, r_def.stdout + r_def.stderr)
        def_snap = Path(str(cfg) + ".v3switch.snap")
        self.assertTrue(def_snap.is_file())
        r_def_rb = _run(["-Action", "rollback", "-SteamRoot", str(self.steam), "-SkipSteamCheck"])
        self.assertEqual(r_def_rb.returncode, 0, r_def_rb.stdout + r_def_rb.stderr)
        self.assertEqual(cfg.read_bytes(), orig.encode("utf-8"))
        self.assertFalse(def_snap.exists())

    def test_large_vdf_rollback_completes_quickly_with_sha256_verify(self) -> None:
        import time

        id3 = 844
        new_play = self.tmp / "V3ModFramework" / "Play.exe"
        new_play.parent.mkdir(parents=True, exist_ok=True)
        new_play.write_bytes(b"MZ")
        new_play = new_play.resolve()

        # Construct a ~650 KB localconfig.vdf to ensure rollback verification never hits 30s timeout.
        pad_entries = "".join(
            f'\t\t\t\t\t"{100000 + i}"\r\n\t\t\t\t\t{{\r\n'
            f'\t\t\t\t\t\t"LastPlayed"\t\t"1700000000"\r\n'
            f'\t\t\t\t\t\t"LaunchOptions"\t\t"-pad_opt_{i} -extra_value_{i:06d}"\r\n'
            f'\t\t\t\t\t}}\r\n'
            for i in range(4500)
        )
        old_launch = f'"{self.play_exe}" --steam-wrap -- %command% -large_vdf'
        large_vdf = _sample_vdf(
            pad_entries
            + f'\t\t\t\t\t"529340"\r\n\t\t\t\t\t{{\r\n'
            + f'\t\t\t\t\t\t"LaunchOptions"\t\t"{_escape_vdf(old_launch)}"\r\n\t\t\t\t\t}}'
        )
        self.assertGreater(len(large_vdf.encode("utf-8")), 500_000)
        _make_steam(self.steam, [(id3, "olivia", "Olivia", 1)], {id3: large_vdf})
        cfg = self.steam / "userdata" / str(id3) / "config" / "localconfig.vdf"
        snap = self.tmp / "large_snap.vdf"

        ri = _run([
            "-Action", "install", "-SteamRoot", str(self.steam),
            "-OnlyIfCurrentMatches", str(self.play_exe),
            "-PlayExe", str(new_play), "-SnapshotPath", str(snap), "-SkipSteamCheck",
        ])
        self.assertEqual(ri.returncode, 0, ri.stdout + ri.stderr)

        t0 = time.monotonic()
        r_rb = _run([
            "-Action", "rollback", "-SteamRoot", str(self.steam),
            "-SnapshotPath", str(snap), "-SkipSteamCheck",
        ])
        elapsed = time.monotonic() - t0
        self.assertEqual(r_rb.returncode, 0, r_rb.stdout + r_rb.stderr)
        self.assertEqual(cfg.read_bytes(), large_vdf.encode("utf-8"))
        self.assertLess(elapsed, 10.0, f"Large VDF rollback took too long: {elapsed:.2f}s")


if __name__ == "__main__":
    unittest.main()
