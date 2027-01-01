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
sys.path[:0] = [str(FRAMEWORK / "tools"), str(FRAMEWORK / "trainer")]
import v3mf_build
from distill_mlp_gbdt import load_binary_model

PLUGIN = "v3_hist_smart_ai"
WEIGHTS = "weights/v3ai_model.bin"


def check_manifest(data: bytes, manifest: dict) -> None:
    """Read the exported V3MF_PluginManifest without executing the plugin."""
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    count, size = struct.unpack_from("<H12xH", data, pe + 6)
    optional = pe + 24
    base = struct.unpack_from("<Q", data, optional + 24)[0]
    sections = []
    for i in range(count):
        length, start, raw_size, raw = struct.unpack_from("<4I", data, optional + size + 40 * i + 8)
        sections.append((start, length, raw, raw_size))

    def offset(rva):
        pos = v3mf_build._rva_to_offset(rva, sections, len(data))
        if pos is None:
            raise ValueError("Unmapped AI manifest data")
        return pos

    directory = offset(struct.unpack_from("<I", data, optional + 112)[0])
    names, functions, strings, ordinals = struct.unpack_from("<4I", data, directory + 24)
    for i in range(names):
        name = struct.unpack_from("<I", data, offset(strings) + i * 4)[0]
        if data.startswith(b"v3mf_plugin_manifest\0", offset(name)):
            ordinal = struct.unpack_from("<H", data, offset(ordinals) + i * 2)[0]
            address = struct.unpack_from("<I", data, offset(functions) + ordinal * 4)[0]
            size, flags, api, _, ident, version, _, _, builds, deps, _ = struct.unpack_from(
                "<4I7Q", data, offset(address))
            # v3mf.h bits 0/1 require the specified build and declare multiplayer safety.
            if (size < 72 or api != manifest["min_api_version"] or flags & 3 != 1
                    or not data.startswith(PLUGIN.encode() + b"\0", offset(ident - base))
                    or not data.startswith(manifest["version"].encode() + b"\0", offset(version - base))
                    or not data.startswith(";".join(manifest["game_builds"]).encode() + b"\0", offset(builds - base))
                    or (deps and data[offset(deps - base)])):
                raise ValueError("AI DLL manifest does not match the standalone plugin")
            return
    raise ValueError("Missing AI manifest")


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
    if (manifest["id"] != PLUGIN or manifest["dll"] != f"{PLUGIN}.dll" or manifest.get("dependencies")
            or not manifest["require_build"] or manifest["multiplayer_safe"]
            or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:[-+][a-zA-Z0-9.-]+)?", version)):
        raise ValueError("Invalid AI plugin.json identity, version, dependencies or single-player settings")
    dll = checked_dll(native / manifest["dll"], host=False)
    check_manifest(dll, manifest)
    host = checked_dll(framework / "dist/version.dll", host=True)
    manifest["dll_sha256"] = hashlib.sha256(dll).hexdigest()

    ini = (native / f"{PLUGIN}.ini").read_bytes()
    config = ConfigParser(inline_comment_prefixes=(";", "#"))
    config.read_string(ini.decode("utf-8-sig"))
    if config.get("general", "weights_path", fallback="") != WEIGHTS:
        raise ValueError("AI configuration does not select the packaged weights")
    model = (native / WEIGHTS).read_bytes()
    _, meta = load_binary_model(model)
    if (model != (plugin / WEIGHTS).read_bytes() or meta["payload_bytes"] != len(model) - 64
            or struct.unpack_from("<I", model, 60)[0] != crc32(model[:60])):
        raise ValueError("AI weights differ from the tested model or have an invalid length or header CRC")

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
        sums = output / "SHA256SUMS.txt"
        (Path(tmp) / sums.name).write_text("".join(
            f"{hashlib.sha256((Path(tmp) / p.name).read_bytes()).hexdigest()}  {p.name}\n" for p in paths
        ), encoding="ascii", newline="\n")
        # A locked second ZIP must not leave a mixed release.
        previous = {}
        try:
            for path in [*paths, sums]:
                old = path.read_bytes() if path.exists() else None
                (Path(tmp) / path.name).replace(path)
                previous[path] = old
        except OSError:
            for path, old in previous.items():
                if old is None:
                    path.unlink()
                else:
                    path.write_bytes(old)
            raise
    return paths


if __name__ == "__main__":
    output = package(FRAMEWORK)[0].parent
    print((output / "SHA256SUMS.txt").read_text("ascii"), end="")
