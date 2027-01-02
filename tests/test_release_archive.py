"""Exercise the standard release workflow's packager without a native build."""

import hashlib
import importlib.util
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import textwrap
import unittest
import zipfile


ROOT = Path(__file__).resolve().parents[1]
FRAMEWORK = 'V3Performance/V3ModFramework.dll'
PLUGINS = ('v3_scheduler', 'v3_memory', 'v3_simulation', 'v3_rendering', 'v3_diagnostics')
MEMBERS = (
    'version.dll', 'V3Performance/Play.exe', 'V3Performance/V3TaskQueue.dll',
    FRAMEWORK, 'V3Performance/设置Steam一键启动.cmd',
    'V3Performance/Setup_Steam_Launch.cmd', 'V3Performance/setup_steam_launch.ps1',
    'V3Performance/content_packs/v3mf.settings/gui/V3MFSettings.gui',
    'V3Performance/content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml',
    'V3Performance/content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml',
    *(f'V3Performance/plugins/{p}/{name}' for p in PLUGINS for name in (f'{p}.dll', 'plugin.json')),
)
FRAMEWORK_ROOT_MEMBERS = tuple(
    'version.dll' if m == 'version.dll' else 'V3ModFramework/' + m.split('/', 1)[1]
    for m in MEMBERS
)
EXPECTED_RESERVED_CHAIN_NAMES = frozenset({
    'version.dll',
    'v3performance.dll',
    'v3scheduler.dll',
    'v3taskqueue.dll',
    'v3memory.dll',
    'v3modframework.dll',
    'v3mod_framework.dll',
    'v3performanceloader.dll',
    'v3_scheduler.dll',
    'v3_memory.dll',
    'v3_simulation.dll',
    'v3_rendering.dll',
    'v3_diagnostics.dll',
    'steam_api64.dll',
})


def _load_module_from_path(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _parse_ps_string_array(text: str, var_name: str) -> list[str]:
    match = re.search(rf"(?ms)\${re.escape(var_name)}\s*=\s*@\((.*?)\)", text)
    assert match is not None, f'Unable to locate ${var_name} array'
    return [item.strip() for item in re.findall(r"'([^']+)'", match.group(1))]


def _parse_cpp_string_array(text: str, var_name: str) -> list[str]:
    match = re.search(rf"(?ms){re.escape(var_name)}\[\]\s*=\s*\{{(.*?)\}};", text)
    assert match is not None, f'Unable to locate {var_name}[] array'
    values: list[str] = []
    for raw in re.findall(r'L?"((?:\\.|[^"\\])*)"', match.group(1)):
        if '\\x' in raw:
            # Decode C++ UTF-8 hex escapes like \xE8\xAE\xBE...
            buf = bytearray()
            i = 0
            while i < len(raw):
                if raw[i:i + 2] == '\\x' and i + 4 <= len(raw):
                    buf.append(int(raw[i + 2:i + 4], 16))
                    i += 4
                else:
                    buf.extend(raw[i].encode('utf-8'))
                    i += 1
            values.append(buf.decode('utf-8'))
        else:
            values.append(raw)
    return values


class ReleaseArchiveTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.dist = self.root / 'dist'
        workflow = (ROOT / '.github/workflows/release.yml').read_text(encoding='utf-8')
        source = re.search(r"(?ms)^\s*\$py = @'\n(.*?)^[ \t]*'@$", workflow)
        self.assertIsNotNone(source, 'Locate the release packaging step')
        self.script = textwrap.dedent(source[1])
        self.name = re.search(r'\$zipName = "([^"]+)"', workflow)[1].replace('$tag', 'v0.5.6')
        for name in (*MEMBERS, 'version_orig.dll', 'V3Performance/chain_dll.txt',
                     'V3Performance/framework.ini', 'V3Performance/V3Performance.dll',
                     'V3Performance/V3Scheduler.dll', 'V3Performance/V3Memory.dll',
                     'V3Performance/plugins/v3_memory/config.ini', 'V3Performance/plugins/other/plugin.json',
                     'plugins/V3PerformanceLoader.dll', 'V3Performance/plugins/extra.dll'):
            path = self.dist / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(name.encode())
        for plugin in PLUGINS:
            directory = self.dist / 'V3Performance/plugins' / plugin
            dll = directory / f'{plugin}.dll'
            (directory / 'plugin.json').write_text(json.dumps({
                'id': plugin, 'dll': dll.name, 'dll_sha256': hashlib.sha256(dll.read_bytes()).hexdigest()
            }), encoding='utf-8')
        with (self.dist / 'V3Performance/Play.exe').open('ab') as launcher:
            for name in ('LICENSE', 'third_party/minhook/LICENSE.txt', 'src/framework/LICENSE'):
                notice = self.root / name
                notice.parent.mkdir(parents=True, exist_ok=True)
                notice.write_bytes((ROOT / name).read_bytes())
                launcher.write(notice.read_bytes())

    def package(self):
        return subprocess.run([sys.executable, '-I', '-B', '-X', 'utf8', '-', self.name],
                              input=self.script, cwd=self.root, capture_output=True, encoding='utf-8')

    def test_standard_archive_and_updater_checksums(self):
        result = self.package()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.name, 'V3Performance-v0.5.6-win64-v3-1.15.3.zip')
        workflow = (ROOT / '.github/workflows/release.yml').read_text(encoding='utf-8')
        self.assertNotIn('-runtime.zip', workflow)
        self.assertEqual(len(MEMBERS), 20)
        output = self.root / 'release_out'
        self.assertFalse((output / 'V3Performance-v0.5.6-win64-v3-1.15.3-runtime.zip').exists())
        archive = output / self.name
        data = {self.name: archive.read_bytes()}
        with zipfile.ZipFile(archive) as z:
            self.assertCountEqual(z.namelist(), MEMBERS)
            for name in MEMBERS:
                data[name] = z.read(name)
                self.assertEqual(data[name], (self.dist / name).read_bytes())
        sums = (output / 'SHA256SUMS.txt').read_text(encoding='utf-8').splitlines()
        self.assertCountEqual(sums, [f'{hashlib.sha256(raw).hexdigest()}  {name}'
                                     for name, raw in data.items()])

    def test_incomplete_plugins_cannot_ship(self):
        manifest = self.dist / 'V3Performance/plugins/v3_memory/plugin.json'
        manifest.unlink()
        result = self.package()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('plugin.json', result.stderr)
        self.assertFalse((self.root / 'release_out/SHA256SUMS.txt').exists())

    def test_stale_digest_cannot_ship(self):
        (self.dist / 'V3Performance/plugins/v3_scheduler/v3_scheduler.dll').write_bytes(b'other build')
        result = self.package()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Invalid plugin identity or digest', result.stderr)
        self.assertFalse((self.root / 'release_out/SHA256SUMS.txt').exists())

    def test_missing_framework_cannot_ship_as_current(self):
        (self.dist / FRAMEWORK).unlink()
        result = self.package()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('V3ModFramework.dll', result.stderr)
        self.assertFalse((self.root / 'release_out/SHA256SUMS.txt').exists())


class ManifestAndReservedNameConsistencyTest(unittest.TestCase):
    """Cross-file SSOT parity checks for the 20-file manifest and 14 reserved chain DLL names."""

    def test_20_file_release_manifest_consistency_across_repo(self):
        expected_v3p = set(MEMBERS)
        expected_v3mf = set(FRAMEWORK_ROOT_MEMBERS)
        self.assertEqual(len(expected_v3p), 20)
        self.assertEqual(len(expected_v3mf), 20)

        # 1. scripts/v3_migrate.py
        v3_migrate = _load_module_from_path('v3_migrate_ssot', ROOT / 'scripts/v3_migrate.py')
        self.assertEqual(set(v3_migrate.release_members_for_root('V3Performance')), expected_v3p)
        self.assertEqual(set(v3_migrate.release_members_for_root('V3ModFramework')), expected_v3mf)

        # 2. scripts/rehearse_upgrade.py
        rehearse = _load_module_from_path('rehearse_ssot', ROOT / 'scripts/rehearse_upgrade.py')
        rehearse_v3p = {'version.dll', *(f'V3Performance/{rel}' for rel in rehearse.FULL)}
        rehearse_v3mf = {'version.dll', *(f'V3ModFramework/{rel}' for rel in rehearse.FULL)}
        self.assertEqual(rehearse_v3p, expected_v3p)
        self.assertEqual(rehearse_v3mf, expected_v3mf)

        # 3. scripts/benchmark_package.py
        bench = _load_module_from_path('bench_pkg_ssot', ROOT / 'scripts/benchmark_package.py')
        self.assertEqual({p.as_posix() for p in bench.MODULES}, expected_v3p)

        # 4. src/launcher/updater.cpp
        updater_cpp = (ROOT / 'src/launcher/updater.cpp').read_text(encoding='utf-8')
        updater_rel = _parse_cpp_string_array(updater_cpp, 'kRootRelativeMembers')
        self.assertEqual({'version.dll', *(f'V3Performance/{r}' for r in updater_rel)}, expected_v3p)
        self.assertEqual({'version.dll', *(f'V3ModFramework/{r}' for r in updater_rel)}, expected_v3mf)

        # 5. .github/workflows/release.yml
        workflow = (ROOT / '.github/workflows/release.yml').read_text(encoding='utf-8')
        wf_list_match = re.search(r'(?ms)files = \[(.*?)\]', workflow)
        self.assertIsNotNone(wf_list_match)
        wf_base = [
            item.encode('utf-8').decode('unicode_escape')
            for item in re.findall(r"'([^']+)'", wf_list_match.group(1))
        ]
        wf_plugins_match = re.search(r"for plugin in \(([^)]+)\):", workflow)
        self.assertIsNotNone(wf_plugins_match)
        wf_plugins = re.findall(r"'([^']+)'", wf_plugins_match.group(1))
        wf_members = set(wf_base) | {
            f'V3Performance/plugins/{p}/{f}' for p in wf_plugins for f in (f'{p}.dll', 'plugin.json')
        }
        self.assertEqual(wf_members, expected_v3p)

        # 6. deploy.ps1
        deploy_ps1 = (ROOT / 'deploy.ps1').read_text(encoding='utf-8-sig')
        deploy_plugins_match = re.search(r"foreach \(\$id in ([^\)]+)\)", deploy_ps1)
        self.assertIsNotNone(deploy_plugins_match)
        deploy_plugins = re.findall(r"'([^']+)'", deploy_plugins_match.group(1))
        self.assertEqual(tuple(deploy_plugins), PLUGINS)
        deploy_members = {
            'version.dll',
            'V3Performance/Play.exe',
            'V3Performance/V3TaskQueue.dll',
            'V3Performance/V3ModFramework.dll',
            'V3Performance/设置Steam一键启动.cmd',
            'V3Performance/Setup_Steam_Launch.cmd',
            'V3Performance/setup_steam_launch.ps1',
            'V3Performance/content_packs/v3mf.settings/gui/V3MFSettings.gui',
            'V3Performance/content_packs/v3mf.settings/localization/english/v3mf_settings_l_english.yml',
            'V3Performance/content_packs/v3mf.settings/localization/simp_chinese/v3mf_settings_l_simp_chinese.yml',
            *(f'V3Performance/plugins/{p}/{f}' for p in deploy_plugins for f in (f'{p}.dll', 'plugin.json')),
        }
        for token in (
            'V3Performance\\V3TaskQueue.dll',
            'V3Performance\\Play.exe',
            'V3Performance\\V3ModFramework.dll',
            'V3Performance\\Setup_Steam_Launch.cmd',
            'V3Performance\\setup_steam_launch.ps1',
            'gui\\V3MFSettings.gui',
            'english\\v3mf_settings_l_english.yml',
            'simp_chinese\\v3mf_settings_l_simp_chinese.yml',
        ):
            self.assertIn(token, deploy_ps1)
        self.assertEqual(deploy_members, expected_v3p)

        # 7. tests/bootstrap.py
        bootstrap_py = (ROOT / 'tests/bootstrap.py').read_text(encoding='utf-8')
        boot_shared_match = re.search(r'(?ms)shared = \{CORE / name for name in \((.*?)\)\}', bootstrap_py)
        self.assertIsNotNone(boot_shared_match)
        boot_base = [
            item.encode('utf-8').decode('unicode_escape')
            for item in re.findall(r"'([^']+)'", boot_shared_match.group(1))
        ]
        boot_official_match = re.search(r"OFFICIAL = \(([^)]+)\)", bootstrap_py)
        self.assertIsNotNone(boot_official_match)
        boot_official = re.findall(r"'([^']+)'", boot_official_match.group(1))
        boot_members = {'version.dll', *(f'V3Performance/{n}' for n in boot_base)} | {
            f'V3Performance/plugins/{p}/{f}' for p in boot_official for f in (f'{p}.dll', 'plugin.json')
        }
        self.assertEqual(boot_members, expected_v3p)

        # 8. src/framework/tools/install_runtime.ps1
        install_ps1 = (ROOT / 'src/framework/tools/install_runtime.ps1').read_text(encoding='utf-8-sig')
        self.assertNotIn('v0.5.4', install_ps1)
        self.assertIn('V3TaskQueue.dll', install_ps1)
        inst_plugins = _parse_ps_string_array(install_ps1, 'OfficialPluginIds')
        inst_block = re.search(r'(?ms)\$ReleaseManifestFiles\s*=\s*@\((.*?)\)', install_ps1)
        self.assertIsNotNone(inst_block)
        inst_base: list[str] = []
        for raw in re.findall(r"""['"]([^'"]+)['"]""", inst_block.group(1)):
            if '$SteamCmdZh' in raw:
                inst_base.append('V3Performance/设置Steam一键启动.cmd')
            else:
                inst_base.append(raw.replace('\\', '/'))
        inst_members = set(inst_base) | {
            f'V3Performance/plugins/{p}/{f}' for p in inst_plugins for f in (f'{p}.dll', 'plugin.json')
        }
        self.assertEqual(inst_members, expected_v3p)

    def test_14_reserved_chain_names_consistency_across_tools_and_updater(self):
        self.assertEqual(len(EXPECTED_RESERVED_CHAIN_NAMES), 14)

        v3_migrate = _load_module_from_path('v3_migrate_res', ROOT / 'scripts/v3_migrate.py')
        self.assertEqual({n.lower() for n in v3_migrate.RESERVED_CHAIN_NAMES}, EXPECTED_RESERVED_CHAIN_NAMES)

        rehearse = _load_module_from_path('rehearse_res', ROOT / 'scripts/rehearse_upgrade.py')
        self.assertEqual({n.lower() for n in rehearse.RESERVED}, EXPECTED_RESERVED_CHAIN_NAMES)

        mgr = _load_module_from_path('v3mf_mgr_res', ROOT / 'src/framework/tools/v3mf_manager.py')
        self.assertEqual({n.lower() for n in mgr.RESERVED_CHAIN_NAMES}, EXPECTED_RESERVED_CHAIN_NAMES)

        updater_cpp = (ROOT / 'src/launcher/updater.cpp').read_text(encoding='utf-8')
        updater_reserved = {n.lower() for n in _parse_cpp_string_array(updater_cpp, 'kReservedChainNames')}
        self.assertEqual(updater_reserved, EXPECTED_RESERVED_CHAIN_NAMES)

        install_ps1 = (ROOT / 'src/framework/tools/install_runtime.ps1').read_text(encoding='utf-8-sig')
        install_reserved = {n.lower() for n in _parse_ps_string_array(install_ps1, 'ReservedChainNames')}
        self.assertEqual(install_reserved, EXPECTED_RESERVED_CHAIN_NAMES)

    @unittest.skipUnless(
        'v3_migrate.py' in (ROOT / 'deploy.ps1').read_text(encoding='utf-8-sig'),
        'pending Wave 3 builder integration of deploy.ps1 and src/bootstrap/version_chain.hpp',
    )
    def test_14_reserved_chain_names_in_deploy_and_version_chain(self):
        deploy_ps1 = (ROOT / 'deploy.ps1').read_text(encoding='utf-8-sig')
        deploy_reserved = {n.lower() for n in _parse_ps_string_array(deploy_ps1, 'reservedChainNames')}
        self.assertEqual(deploy_reserved, EXPECTED_RESERVED_CHAIN_NAMES)

        vc_hpp = (ROOT / 'src/bootstrap/version_chain.hpp').read_text(encoding='utf-8')
        vc_reserved = {n.lower() for n in _parse_cpp_string_array(vc_hpp, 'kReserved')}
        self.assertEqual(vc_reserved, EXPECTED_RESERVED_CHAIN_NAMES)


class CheckDocsSluggerRegressionTest(unittest.TestCase):
    """Ensure scripts/check_docs.py works on Python 3.13+ with byte-identical Python 3.12 anchors."""

    def test_slugger_matches_golden_vectors_and_docs_requirements_intact(self):
        reqs = (ROOT / 'scripts/docs-requirements.txt').read_text(encoding='utf-8').splitlines()
        self.assertIn('markdown-it-py==3.0.0', reqs)
        self.assertIn('github-slugger==0.0.3', reqs)

        scripts_dir = str(ROOT / 'scripts')
        added = scripts_dir not in sys.path
        if added:
            sys.path.insert(0, scripts_dir)
        try:
            check_docs = _load_module_from_path('check_docs_test_mod', ROOT / 'scripts/check_docs.py')
        finally:
            if added and scripts_dir in sys.path:
                sys.path.remove(scripts_dir)

        # Built-in self-check (also cross-checks external github-slugger when importable on Py3.12).
        check_docs.verify_slugger()

        # Edge cases: non-str input, empty string, duplicate collisions, surrogate safety.
        slugger = check_docs.CompatGithubSlugger()
        self.assertEqual(slugger.slug(''), '')
        self.assertEqual(slugger.slug(''), '-1')
        self.assertEqual(check_docs.CompatGithubSlugger().slug(None), '')
        self.assertEqual(check_docs.CompatGithubSlugger().slug('A / B: C (1.15.3)'), 'a--b-c-1153')
        self.assertEqual(check_docs.CompatGithubSlugger().slug('Keep_Case-OK', maintain_case=True), 'Keep_Case-OK')

        # If github-slugger==0.0.3 is installed in site-packages, parse its raw regex.py text
        # (without importing it on Py3.13) and prove exact 65,536-entry BMP table identity.
        spec = importlib.util.find_spec('github_slugger')
        if spec is not None and spec.origin:
            regex_file = Path(spec.origin).parent / 'regex.py'
            if regex_file.is_file():
                raw = regex_file.read_text(encoding='utf-8')
                s_line = next(ln for ln in raw.splitlines() if ln.startswith('single_byte = '))
                s_raw = s_line.split('single_byte = ', 1)[1][1:-1]
                units: list[int] = []
                i = 0
                while i < len(s_raw):
                    if s_raw[i] == '\\' and s_raw[i + 1] == 'x':
                        units.append(int(s_raw[i + 2:i + 4], 16))
                        i += 4
                    elif s_raw[i] == '\\' and s_raw[i + 1] == 'u':
                        units.append(int(s_raw[i + 2:i + 6], 16))
                        i += 6
                    else:
                        units.append(ord(s_raw[i]))
                        i += 1
                expected_table = bytearray(0x10000)
                j = 0
                while j < len(units):
                    if j + 2 < len(units) and units[j + 1] == ord('-'):
                        for c in range(units[j], units[j + 2] + 1):
                            expected_table[c] = 1
                        j += 3
                    else:
                        expected_table[units[j]] = 1
                        j += 1
                self.assertEqual(check_docs._SLUG_SINGLE_TABLE, expected_table)

        # Full repository Markdown link & anchor validation runs when markdown_it is installed.
        if check_docs.MarkdownIt is not None:
            check_docs.check_links()
