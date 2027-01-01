#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Package the tested AI plugin and the standalone framework host without rebuilding."""

from configparser import ConfigParser
import hashlib
import json
from pathlib import Path
import re
import struct
import sys
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo
from zlib import crc32

FRAMEWORK = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(FRAMEWORK / "tools"))
import v3mf_build

PLUGIN = "v3_hist_smart_ai"
WEIGHTS = "weights/v3ai_model.bin"


def checked_dll(path: Path, *, host: bool) -> bytes:
    info = v3mf_build.inspect_pe(path)
    if info["machine"] != 0x8664:
        raise ValueError(f"{path.name} must be Windows x64")
    errors = v3mf_build.check_pe_compliance(path, is_host=host, expect_version_proxy=host)
    if not host:
        missing = {"v3mf_plugin_manifest", "v3mf_plugin_load", "v3ai_eval_candidate"} - set(info["exports"])
        if missing:
            errors.append(f"Missing AI exports: {sorted(missing)}")
    if errors:
        raise ValueError(f"{path.name}: " + ", ".join(errors))
    return path.read_bytes()


def package(framework: Path) -> list[Path]:
    plugin = framework / "plugins" / PLUGIN
    native = plugin / "native"
    manifest = json.loads((native / "plugin.json").read_text(encoding="utf-8-sig"))
    version = manifest["version"]
    if (manifest["id"] != PLUGIN or manifest["dll"] != f"{PLUGIN}.dll"
            or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:[-+][a-zA-Z0-9.-]+)?", version)):
        raise ValueError("Invalid AI plugin.json identity or version")
    dll = checked_dll(native / manifest["dll"], host=False)
    host = checked_dll(framework / "dist/version.dll", host=True)
    manifest["dll_sha256"] = hashlib.sha256(dll).hexdigest()

    ini = (native / f"{PLUGIN}.ini").read_bytes()
    config = ConfigParser(inline_comment_prefixes=(";", "#"))
    config.read_string(ini.decode("utf-8-sig"))
    if config.get("general", "weights_path", fallback="") != WEIGHTS:
        raise ValueError("AI configuration does not select the packaged weights")
    model = (native / WEIGHTS).read_bytes()
    if (len(model) <= 64 or model[:8] != b"V3AI\x01\0\0\0"
            or struct.unpack_from("<II", model, 32) != (len(model) - 64, crc32(model[64:]))
            or struct.unpack_from("<I", model, 60)[0] != crc32(model[:60])):
        raise ValueError("Invalid V3AI v1 model header, length or CRC")

    prefix = f"binaries/V3ModFramework/plugins/{PLUGIN}/"
    files = {
        "INSTALL.md": (plugin / "INSTALL.md").read_bytes(),
        "LICENSE": (framework / "LICENSE").read_bytes(),
        "third_party/minhook/LICENSE.txt": (framework / "third_party/minhook/LICENSE.txt").read_bytes(),
        prefix + manifest["dll"]: dll,
        prefix + "plugin.json": (json.dumps(manifest, indent=2, ensure_ascii=False) + "\n").encode(),
        prefix + f"{PLUGIN}.ini": ini,
        prefix + WEIGHTS: model,
    }
    standalone = {
        "binaries/version.dll": host,
        "binaries/V3ModFramework/framework.ini": b"[discovery]\nscan_enabled_mods=0\n",
    }
    output = framework / "release_out" / PLUGIN
    output.mkdir(parents=True, exist_ok=True)
    paths = []
    with tempfile.TemporaryDirectory(dir=output) as tmp:
        for kind, entries in (("plugin", files), ("standalone", files | standalone)):
            name = f"{PLUGIN}-v{version}-win64-{kind}.zip"
            archive = Path(tmp) / name
            with ZipFile(archive, "w") as z:
                for key, data in entries.items():
                    z.writestr(ZipInfo(key), data, compress_type=ZIP_DEFLATED)
            with ZipFile(archive) as z:
                if z.namelist() != list(entries) or any(z.read(k) != v for k, v in entries.items()):
                    raise ValueError(f"ZIP verification failed: {name}")
            paths.append(output / name)
        for path in paths:
            (Path(tmp) / path.name).replace(path)
    return paths


if __name__ == "__main__":
    for archive in package(FRAMEWORK):
        print(f"{hashlib.sha256(archive.read_bytes()).hexdigest()}  {archive}")
