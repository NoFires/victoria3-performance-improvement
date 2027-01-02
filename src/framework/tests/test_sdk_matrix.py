"""Out-of-tree multi-compiler SDK verification matrix (Zig / MSVC / MSYS2 UCRT64).

SPDX-License-Identifier: MIT
"""
from __future__ import annotations

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

FRAMEWORK_ROOT = Path(__file__).resolve().parents[1]
if str(FRAMEWORK_ROOT) not in sys.path:
    sys.path.insert(0, str(FRAMEWORK_ROOT))

from tools import v3mf_build as build, v3mf_manager as mgr

GFX_DLLS = mgr.CAPABILITY_SYSTEM_DLLS["gfx"]
_MSVC_ENV_CACHE: dict[str, str] | None | bool = False
_UCRT64_ENV_CACHE: dict[str, str] | None | bool = False


def _ignore_local(_directory: str, names: list[str]) -> set[str]:
    ignored: set[str] = set()
    for name in names:
        low = name.lower()
        if name == ".local" or low.endswith(".dll") or low == "dispatch.user.ini":
            ignored.add(name)
    return ignored


def _copy_example_out_of_tree(example_name: str, dst_parent: Path) -> Path:
    src = FRAMEWORK_ROOT / "examples" / example_name
    dst = dst_parent / example_name
    shutil.copytree(src, dst, ignore=_ignore_local)
    return dst


def _parse_pdx_loc_bom(path: Path, expected_header: str) -> set[str]:
    raw = path.read_bytes()
    if not raw.startswith(b"\xef\xbb\xbf"):
        raise AssertionError(f"{path} missing UTF-8 BOM")
    lines = [ln.rstrip("\r\n") for ln in raw.decode("utf-8-sig").splitlines() if ln.strip()]
    if not lines or lines[0].strip() != expected_header:
        raise AssertionError(f"{path} expected {expected_header!r}, got {lines[:1]!r}")
    keys: set[str] = set()
    pat = re.compile(r'^\s+([A-Za-z0-9_]+):(?:\d+)?\s+"(.+)"\s*$')
    for ln in lines[1:]:
        if ln.lstrip().startswith("#"):
            continue
        m = pat.match(ln)
        if not m:
            raise AssertionError(f"{path}: malformed line {ln!r}")
        keys.add(m.group(1))
    return keys


def _find_vcvars64() -> Path | None:
    candidates: list[Path] = []
    vs_install = os.environ.get("VSINSTALLDIR")
    if vs_install:
        candidates.append(Path(vs_install) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat")
    for pf_var in ("ProgramFiles(x86)", "ProgramFiles"):
        pf = os.environ.get(pf_var)
        if not pf:
            continue
        for year in ("2022", "2025", "2019"):
            for edition in ("BuildTools", "Community", "Professional", "Enterprise"):
                candidates.append(
                    Path(pf)
                    / "Microsoft Visual Studio"
                    / year
                    / edition
                    / "VC"
                    / "Auxiliary"
                    / "Build"
                    / "vcvars64.bat"
                )
    for cand in candidates:
        if cand.is_file():
            return cand
    vswhere = Path(os.environ.get("ProgramFiles(x86)", "")) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    if vswhere.is_file():
        proc = subprocess.run(
            [str(vswhere), "-latest", "-products", "*", "-requires",
             "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=15,
            check=False,
        )
        if proc.returncode == 0 and proc.stdout.strip():
            cand = Path(proc.stdout.strip()) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
            if cand.is_file():
                return cand
    return None


def _detect_msvc_env() -> dict[str, str] | None:
    global _MSVC_ENV_CACHE
    if _MSVC_ENV_CACHE is not False:
        return _MSVC_ENV_CACHE

    if shutil.which("cl.exe") and shutil.which("cmake.exe") and shutil.which("ninja.exe"):
        env = os.environ.copy()
        env["V3MF_SDK"] = str(FRAMEWORK_ROOT)
        _MSVC_ENV_CACHE = env
        return env

    vcvars = _find_vcvars64()
    if not vcvars:
        _MSVC_ENV_CACHE = None
        return None

    with tempfile.TemporaryDirectory(prefix="v3mf_vcvars_") as td:
        probe = Path(td) / "probe.bat"
        probe.write_text(f'@echo off\r\ncall "{vcvars}" >nul || exit /b 1\r\nset\r\n', encoding="ascii")
        proc = subprocess.run(
            ["cmd.exe", "/c", str(probe)],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=30,
            check=False,
        )
    if proc.returncode != 0:
        _MSVC_ENV_CACHE = None
        return None

    env: dict[str, str] = {}
    for line in proc.stdout.splitlines():
        if "=" not in line:
            continue
        k, v = line.split("=", 1)
        if k:
            env[k] = v
    env["V3MF_SDK"] = str(FRAMEWORK_ROOT)
    path_val = env.get("PATH") or env.get("Path") or ""
    if not (shutil.which("cl.exe", path=path_val) and shutil.which("cmake.exe", path=path_val)
            and shutil.which("ninja.exe", path=path_val)):
        _MSVC_ENV_CACHE = None
        return None
    _MSVC_ENV_CACHE = env
    return env


def _detect_ucrt64_env() -> dict[str, str] | None:
    global _UCRT64_ENV_CACHE
    if _UCRT64_ENV_CACHE is not False:
        return _UCRT64_ENV_CACHE

    candidates = []
    if os.environ.get("MSYS2_UCRT64_BIN"):
        candidates.append(Path(os.environ["MSYS2_UCRT64_BIN"]))
    for drive in ("C", "D", "E"):
        candidates.append(Path(f"{drive}:/msys64/ucrt64/bin"))

    for bin_dir in candidates:
        gxx = bin_dir / "g++.exe"
        cmake = bin_dir / "cmake.exe"
        ninja = bin_dir / "ninja.exe"
        if gxx.is_file() and cmake.is_file() and ninja.is_file():
            env = os.environ.copy()
            env["PATH"] = f"{bin_dir}{os.pathsep}{env.get('PATH', '')}"
            env["CC"] = str(bin_dir / "gcc.exe")
            env["CXX"] = str(gxx)
            env["V3MF_SDK"] = str(FRAMEWORK_ROOT)
            _UCRT64_ENV_CACHE = env
            return env

    _UCRT64_ENV_CACHE = None
    return None


def _resolve_in_env(exe: str, env: dict[str, str]) -> str:
    path_val = env.get("PATH") or env.get("Path") or ""
    found = shutil.which(exe, path=path_val)
    return found if found else exe


def _run_checked(cmd: list[str], *, env: dict[str, str], cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    resolved_cmd = [_resolve_in_env(cmd[0], env), *cmd[1:]]
    proc = subprocess.run(
        resolved_cmd,
        cwd=str(cwd) if cwd else None,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=180,
        check=False,
    )
    if proc.returncode != 0:
        raise AssertionError(f"Command failed (rc={proc.returncode}): {resolved_cmd}\n{proc.stdout}")
    return proc


@unittest.skipUnless(os.name == "nt", "Win64 SDK matrix")
class TestSdkMatrixZig(unittest.TestCase):
    def test_zig_examples_and_lite_scaffold_out_of_tree(self) -> None:
        try:
            tc = build.detect_toolchain(FRAMEWORK_ROOT, bootstrap_zig=False)
        except RuntimeError as exc:
            self.skipTest(f"Zig/Clang toolchain not installed locally: {exc}")

        with tempfile.TemporaryDirectory(prefix="v3mf_matrix_zig_") as td:
            work = Path(td)

            # 1) 11_dispatch_cpp out-of-tree: compile + check + offline test.
            dispatch_dir = _copy_example_out_of_tree("11_dispatch_cpp", work)
            dll_11 = build.compile_plugin_target(
                FRAMEWORK_ROOT, tc, dispatch_dir, werror=True, strict_imports=True, update_manifest=True
            )
            rep_11 = build.check_project(dispatch_dir)
            self.assertTrue(rep_11["ok"], rep_11)
            self.assertTrue(rep_11["early_init"])
            self.assertEqual(rep_11["capabilities"], ["content", "gui", "config"])
            info_11 = mgr.parse_pe_summary(dll_11, plugin=True)
            self.assertFalse(set(x.lower() for x in info_11["imports"]) & GFX_DLLS)
            exe_11 = build.test_plugin(FRAMEWORK_ROOT, tc, dispatch_dir, run=True, werror=True)
            self.assertTrue(exe_11.is_file())

            # 2) 12_gfx_overlay_cpp out-of-tree: compile (-fno-exceptions -fno-rtti) + 0 static gfx imports + test.
            gfx_dir = _copy_example_out_of_tree("12_gfx_overlay_cpp", work)
            en_keys = _parse_pdx_loc_bom(
                gfx_dir / "native/content_packs/example.gfx_overlay.labels/localization/english/gfx_overlay_l_english.yml",
                "l_english:",
            )
            zh_keys = _parse_pdx_loc_bom(
                gfx_dir / "native/content_packs/example.gfx_overlay.labels/localization/simp_chinese/gfx_overlay_l_simp_chinese.yml",
                "l_simp_chinese:",
            )
            self.assertEqual(en_keys, zh_keys)
            self.assertEqual(en_keys, {"V3MF_GFX_OVERLAY_ENABLED", "V3MF_GFX_OVERLAY_ROUTES"})

            dll_12 = build.compile_plugin_target(
                FRAMEWORK_ROOT, tc, gfx_dir, werror=True, strict_imports=True, update_manifest=True
            )
            rep_12 = build.check_project(gfx_dir)
            self.assertTrue(rep_12["ok"], rep_12)
            self.assertTrue(rep_12["early_init"])
            self.assertEqual(set(rep_12["capabilities"]), {"content", "gui", "config", "gfx"})
            info_12 = mgr.parse_pe_summary(dll_12, plugin=True)
            imports_12 = {x.lower() for x in info_12["imports"]}
            self.assertFalse(imports_12 & GFX_DLLS, f"Unexpected static graphics import: {imports_12 & GFX_DLLS}")
            self.assertFalse(imports_12 & mgr.FORBIDDEN_RUNTIME_DLLS)
            exe_12 = build.test_plugin(FRAMEWORK_ROOT, tc, gfx_dir, run=True, werror=True)
            self.assertTrue(exe_12.is_file())

            # 3) new-mod --profile lite out-of-tree: compile + check + test.
            scaffold = mgr.scaffold_new_mod(
                "matrix.lite", work / "lite_out", lang="cpp", template="service", profile="lite"
            )
            lite_root = Path(scaffold["mod_root"])
            build.compile_plugin_target(
                FRAMEWORK_ROOT, tc, lite_root, werror=True, strict_imports=True, update_manifest=True
            )
            rep_lite = build.check_project(lite_root)
            self.assertTrue(rep_lite["ok"], rep_lite)
            exe_lite = build.test_plugin(FRAMEWORK_ROOT, tc, lite_root, run=True, werror=True)
            self.assertTrue(exe_lite.is_file())


@unittest.skipUnless(os.name == "nt", "Win64 SDK matrix")
class TestSdkMatrixMsvc(unittest.TestCase):
    def test_msvc_examples_out_of_tree(self) -> None:
        env = _detect_msvc_env()
        if not env:
            self.skipTest("MSVC x64 + CMake + Ninja toolchain not available")

        with tempfile.TemporaryDirectory(prefix="v3mf_matrix_msvc_") as td:
            work = Path(td)

            # 1) 11_dispatch_cpp: out-of-tree CMake + Ninja Release (/MT) + --check-plugin + CTest (3/3).
            src_11 = _copy_example_out_of_tree("11_dispatch_cpp", work)
            bld_11 = work / "build_11"
            _run_checked(
                ["cmake", "-S", str(src_11), "-B", str(bld_11), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"],
                env=env,
            )
            _run_checked(["cmake", "--build", str(bld_11)], env=env)
            rep_11 = build.check_project(bld_11 / "plugin")
            self.assertTrue(rep_11["ok"], rep_11)
            out_11 = _run_checked(["ctest", "--test-dir", str(bld_11), "--output-on-failure"], env=env).stdout
            self.assertIn("dispatch_offline", out_11)
            self.assertIn("dispatch_main_only", out_11)
            self.assertIn("dispatch_repack_preserve", out_11)

            # 2) 12_gfx_overlay_cpp: out-of-tree CMake + Ninja Release (/MT) + 0 static gfx imports + CTest.
            src_12 = _copy_example_out_of_tree("12_gfx_overlay_cpp", work)
            bld_12 = work / "build_12"
            _run_checked(
                ["cmake", "-S", str(src_12), "-B", str(bld_12), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"],
                env=env,
            )
            _run_checked(["cmake", "--build", str(bld_12)], env=env)
            rep_12 = build.check_project(bld_12 / "plugin")
            self.assertTrue(rep_12["ok"], rep_12)
            self.assertEqual(set(rep_12["capabilities"]), {"content", "gui", "config", "gfx"})
            info_12 = mgr.parse_pe_summary(bld_12 / "plugin" / "gfx_overlay_demo.dll", plugin=True)
            imports_12 = {x.lower() for x in info_12["imports"]}
            self.assertFalse(imports_12 & GFX_DLLS, f"Unexpected static graphics import: {imports_12 & GFX_DLLS}")
            self.assertFalse(imports_12 & mgr.FORBIDDEN_RUNTIME_DLLS)
            out_12 = _run_checked(["ctest", "--test-dir", str(bld_12), "--output-on-failure"], env=env).stdout
            self.assertIn("gfx_overlay_offline", out_12)

    def test_msvc_heavy_scaffold_and_negative_checks(self) -> None:
        env = _detect_msvc_env()
        if not env:
            self.skipTest("MSVC x64 + CMake + Ninja toolchain not available")

        with tempfile.TemporaryDirectory(prefix="v3mf_matrix_msvc_neg_") as td:
            work = Path(td)

            # 1) new-mod --profile heavy out-of-tree build with MSVC + Ninja.
            scaffold = mgr.scaffold_new_mod(
                "matrix.heavy", work / "heavy_out", lang="cpp", template="basic", profile="heavy"
            )
            heavy_root = Path(scaffold["mod_root"])
            heavy_bld = work / "build_heavy"
            _run_checked(
                ["cmake", "-S", str(heavy_root), "-B", str(heavy_bld), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"],
                env=env,
            )
            _run_checked(["cmake", "--build", str(heavy_bld)], env=env)
            rep_heavy = build.check_project(heavy_bld / "plugin")
            self.assertTrue(rep_heavy["ok"], rep_heavy)
            if (heavy_bld / "CTestTestfile.cmake").is_file():
                _run_checked(["ctest", "--test-dir", str(heavy_bld), "--output-on-failure"], env=env)

            # 2) Negative test: /MD (MultiThreadedDLL) MUST be rejected by FORBIDDEN_RUNTIME_DLLS.
            md_src = work / "neg_md"
            (md_src / "native").mkdir(parents=True)
            (md_src / "native" / "neg_md.cpp").write_text(
                '#include <windows.h>\n'
                '#include <cstdio>\n'
                '#include "v3mf_sdk.h"\n'
                'V3MF_PLUGIN_MANIFEST_EX("matrix.neg_md", "1.0.0", "V3MF", "Negative MD test",\n'
                '                        "*", nullptr, nullptr, 0u, 2u);\n'
                'V3MF_EXPORT int v3mf_plugin_load(const V3MF_API *api) {\n'
                '    char buf[32];\n'
                '    std::snprintf(buf, sizeof(buf), "%u", api ? api->api_version : 0u);\n'
                '    return buf[0] ? V3MF_OK : V3MF_EFAIL;\n'
                '}\n',
                encoding="utf-8",
            )
            (md_src / "native" / "plugin.json").write_text(
                '{"id":"matrix.neg_md","name":"NegMD","author":"V3MF","version":"1.0.0",'
                '"description":"Negative MD test","min_api_version":2,"early_init":false,'
                '"require_build":false,"game_builds":"*","dll":"neg_md.dll",'
                '"dll_sha256":"","dependencies":[],"capabilities":[]}\n',
                encoding="utf-8",
            )
            (md_src / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.20)\n'
                'project(neg_md LANGUAGES CXX)\n'
                'set(CMAKE_CXX_STANDARD 20)\n'
                'set(CMAKE_CXX_STANDARD_REQUIRED ON)\n'
                'find_package(V3mfSdk 1.0 CONFIG REQUIRED HINTS "$ENV{V3MF_SDK}/cmake")\n'
                'add_library(neg_md SHARED native/neg_md.cpp)\n'
                'v3mf_configure_plugin(TARGET neg_md MANIFEST native/plugin.json NO_CHECK_PLUGIN)\n'
                'set_property(TARGET neg_md PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")\n'
                'add_custom_target(write_manifest ALL\n'
                '    COMMAND "${CMAKE_COMMAND}" "-DDLL=$<TARGET_FILE:neg_md>"\n'
                '            "-DMANIFEST=${CMAKE_CURRENT_SOURCE_DIR}/native/plugin.json"\n'
                '            -P "${V3mfSdk_DIR}/V3mfSdkManifest.cmake"\n'
                '    DEPENDS neg_md VERBATIM)\n',
                encoding="utf-8",
            )
            md_bld = work / "build_neg_md"
            _run_checked(
                ["cmake", "-S", str(md_src), "-B", str(md_bld), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"],
                env=env,
            )
            _run_checked(["cmake", "--build", str(md_bld)], env=env)
            rep_md = build.check_project(md_bld / "plugin")
            self.assertFalse(rep_md["ok"], "Expected /MD plugin to fail check_project")
            info_md = mgr.parse_pe_summary(md_bld / "plugin" / "neg_md.dll", plugin=True)
            forbidden_hit = {x.lower() for x in info_md["imports"]} & mgr.FORBIDDEN_RUNTIME_DLLS
            self.assertTrue(forbidden_hit, f"Expected forbidden MSVC runtime import in {info_md['imports']}")
            self.assertTrue(
                any(dll in err.lower() for err in rep_md["errors"] for dll in forbidden_hit),
                rep_md["errors"],
            )

            # 3) Negative test: V3mfSdkConfigVersion.cmake rejects incompatible major version 2.0.
            ver_src = work / "neg_version"
            ver_src.mkdir()
            (ver_src / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.20)\n'
                'project(neg_ver LANGUAGES CXX)\n'
                'find_package(V3mfSdk 2.0 CONFIG REQUIRED HINTS "$ENV{V3MF_SDK}/cmake")\n',
                encoding="utf-8",
            )
            proc_ver = subprocess.run(
                [_resolve_in_env("cmake", env), "-S", str(ver_src), "-B", str(work / "build_neg_ver"), "-G", "Ninja"],
                env=env,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=60,
                check=False,
            )
            self.assertNotEqual(proc_ver.returncode, 0, "Expected V3mfSdk 2.0 find_package to fail")
            self.assertIn("1.0.0", proc_ver.stdout)


@unittest.skipUnless(os.name == "nt", "Win64 SDK matrix")
class TestSdkMatrixMsys2Ucrt64(unittest.TestCase):
    def test_ucrt64_examples_out_of_tree(self) -> None:
        env = _detect_ucrt64_env()
        if not env:
            self.skipTest("MSYS2 UCRT64 g++ + cmake + ninja not installed on this host")

        with tempfile.TemporaryDirectory(prefix="v3mf_matrix_ucrt64_") as td:
            work = Path(td)
            for example_name, expected_caps in (
                ("11_dispatch_cpp", {"content", "gui", "config"}),
                ("12_gfx_overlay_cpp", {"content", "gui", "config", "gfx"}),
            ):
                src = _copy_example_out_of_tree(example_name, work)
                bld = work / f"build_{example_name}"
                _run_checked(
                    ["cmake", "-S", str(src), "-B", str(bld), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release"],
                    env=env,
                )
                _run_checked(["cmake", "--build", str(bld)], env=env)
                rep = build.check_project(bld / "plugin")
                self.assertTrue(rep["ok"], rep)
                self.assertEqual(set(rep["capabilities"]), expected_caps)
                dll = bld / "plugin" / rep["dll"]
                imports = {x.lower() for x in mgr.parse_pe_summary(dll, plugin=True)["imports"]}
                self.assertFalse(imports & mgr.FORBIDDEN_RUNTIME_DLLS)
                self.assertFalse(imports & GFX_DLLS)
                _run_checked(["ctest", "--test-dir", str(bld), "--output-on-failure"], env=env)


if __name__ == "__main__":
    unittest.main()
