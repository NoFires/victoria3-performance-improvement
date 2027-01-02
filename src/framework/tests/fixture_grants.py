"""Grant only named offline fixtures in their isolated test directories."""
from pathlib import Path
import os
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools import v3mf_manager as mgr


def prepare(kind: str, cleanup: bool = False) -> None:
    if kind == "observer":
        root = Path.cwd()
        if not re.fullmatch(r"hook-service-[0-9a-f]{32}", root.name) or root.parent != ROOT.parents[1] / ".local":
            raise ValueError("expected build.ps1's isolated hook test")
        fw = root / "V3ModFramework"
        exe = root / "check.exe"
        roots = [("legacy", fw / "plugins")]
        expected = {"test.observer"}
    elif kind == "rollback":
        fw = Path(os.environ["V3MF_FRAMEWORK_DIR"])
        if not re.fullmatch(r"v3mf_seh_\d+", fw.name):
            raise ValueError("expected rollback fixture")
        exe = ROOT / ".local/build_tests/test_safe_hook_and_rollback.exe"
        roots = [("override", fw / "plugins")]
        expected = {"test.fixture.good", "test.fixture.fail", "test.fixture.crash"}
    elif kind == "discovery":
        fw = Path(os.environ["V3MF_FRAMEWORK_DIR"])
        root = fw.parent.parent
        if not re.fullmatch(r"v3mf_disc_\d+", root.name) or fw != root / "binaries/V3ModFramework":
            raise ValueError("expected discovery fixture")
        exe = fw.parent / "child_host.exe"
        roots = [("legacy", fw / "plugins"), ("primary", fw.parent / "V3Performance/plugins"),
                 ("mod", root / "userdir/沙盒Mod_中文测试/native")]
        expected = {"test.dep.a", "test.dep.b", "test.dep.c", "test.disabled.one",
                    "test.cycle.x", "test.cycle.y", "v3nl_legacy"}
    else:
        raise ValueError("unknown fixture")

    build = mgr.parse_pe_build_id_fast(exe)
    plugins, shadowed, rejected = mgr._select_plugins(roots, [])
    if not build or shadowed or rejected or {p["id"] for p in plugins} != expected:
        raise ValueError(f"invalid {kind} fixture: {build}, {[p['id'] for p in plugins]}")
    for p in plugins:
        mgr._load_policy(fw, p, build)
        grant, fault, pending = mgr._policy_files(fw, p)
        if pending.exists():
            raise AssertionError("pending marker not cleared")
        fault.unlink(missing_ok=True)
        if cleanup:
            grant.unlink(missing_ok=True)
        else:
            mgr._write_grant(fw, p, mgr._cap_mask(p["requested_capabilities"]))
    if cleanup:
        (fw / "trust").rmdir()


if __name__ == "__main__":
    prepare(sys.argv[1], sys.argv[2:] == ["--cleanup"])
