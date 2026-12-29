"""Safe Steam Workshop publisher for the notice-only V3 Performance listing.

Adapted from the local Steamworks C-API flow (STEAMUGC_INTERFACE_VERSION013 /
SteamUtils009) for AppID 529340 (Victoria 3). Unlike a code mod publisher,
this script strictly enforces a notice-only allowlist so NO DLL, EXE, script,
or game override directory can ever be staged or uploaded.

Default mode is dry-run (builds a clean staging bundle under .local/ and
validates all Steam Workshop limits without touching Steam). Pass --publish
to submit updates to the running Steam desktop client.
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import (
    POINTER,
    Structure,
    byref,
    c_bool,
    c_char_p,
    c_int32,
    c_uint32,
    c_uint64,
    c_void_p,
)
import json
import os
from pathlib import Path
import re
import shutil
import sys
import time

APP_ID = 529340
UGC_INTERFACE_VERSION = b"STEAMUGC_INTERFACE_VERSION013"
UTILS_INTERFACE_VERSION = b"SteamUtils009"

REPO_ROOT = Path(__file__).resolve().parent.parent
WORKSHOP_DIR = REPO_ROOT / "workshop"
LOCAL_DIR = REPO_ROOT / ".local"
STAGING_DIR = LOCAL_DIR / "workshop_staging"
WORKSHOP_ID_FILE = LOCAL_DIR / "workshop_id.txt"

ALLOWED_CONTENT_FILES = (
    ".metadata/metadata.json",
    "thumbnail.png",
    "NOTICE.txt",
)

FORBIDDEN_SUFFIXES = {
    ".dll", ".exe", ".sys", ".asi", ".so", ".dylib",
    ".ps1", ".psm1", ".bat", ".cmd", ".sh", ".vbs", ".js", ".py",
    ".zip", ".7z", ".rar", ".tar", ".gz",
}

VISIBILITY_MAP = {
    "public": 0,
    "friends": 1,
    "private": 2,
    "unlisted": 3,
}

PREVIEW_MAX_BYTES = 950_000
DESCRIPTION_MAX_UTF8_BYTES = 8_000

UPDATE_STATUS_NAMES = {
    0: "Invalid",
    1: "PreparingConfig",
    2: "PreparingContent",
    3: "UploadingContent",
    4: "UploadingPreviewFile",
    5: "CommittingChanges",
}


class CreateItemResult_t(Structure):
    _fields_ = [
        ("m_eResult", c_int32),
        ("m_nPublishedFileId", c_uint64),
        ("m_bUserNeedsToAcceptWorkshopLegalAgreement", c_bool),
    ]


class SubmitItemUpdateResult_t(Structure):
    _fields_ = [
        ("m_eResult", c_int32),
        ("m_bUserNeedsToAcceptWorkshopLegalAgreement", c_bool),
        ("m_nPublishedFileId", c_uint64),
    ]


class SteamParamStringArray_t(Structure):
    _fields_ = [
        ("m_ppStrings", POINTER(c_char_p)),
        ("m_nNumStrings", c_int32),
    ]


def md_to_steam_bbcode(md_text: str) -> str:
    """Convert clean Markdown into Steam Workshop BBCode."""
    lines = md_text.splitlines()
    out: list[str] = []
    in_list = False
    in_code = False

    def convert_inline(s: str) -> str:
        s = re.sub(r"\[!\[[^\]]*\]\([^)]*\)\]\([^)]*\)", "", s)
        s = re.sub(
            r"\[([^\]]+)\]\((https?://[^)\s]+)\)",
            lambda m: f"[url={m.group(2)}]{m.group(1)}[/url]",
            s,
        )
        s = re.sub(r"\[[^\]]+\]\(README(?:_CN)?\.md\)", "", s)
        # Bold **text** -> [b]text[/b], then italic *text* -> [i]text[/i]
        s = re.sub(r"\*\*([^*]+)\*\*", r"[b]\1[/b]", s)
        s = re.sub(r"(?<!\*)\*([^*\n]+)\*(?!\*)", r"[i]\1[/i]", s)
        s = re.sub(r"`([^`]+)`", r"[i]\1[/i]", s)
        s = re.sub(r"<(https?://[^>]+)>", r"[url=\1]\1[/url]", s)
        return s.strip()

    for raw in lines:
        line = raw.rstrip()
        if line.strip().startswith("```"):
            if in_list:
                out.append("[/list]")
                in_list = False
            out.append("[/code]" if in_code else "[code]")
            in_code = not in_code
            continue
        if in_code:
            out.append(line)
            continue

        stripped = line.strip()
        if stripped.startswith("[![") or stripped in ("|", "---", ""):
            if in_list and stripped == "":
                out.append("[/list]")
                in_list = False
            if stripped == "" and (not out or out[-1] != ""):
                out.append("")
            continue
        if "README.md" in stripped and "README_CN.md" in stripped:
            continue

        if stripped.startswith("# "):
            if in_list:
                out.append("[/list]")
                in_list = False
            out.append(f"[h1]{convert_inline(stripped[2:])}[/h1]")
        elif stripped.startswith("## "):
            if in_list:
                out.append("[/list]")
                in_list = False
            out.append(f"[h2]{convert_inline(stripped[3:])}[/h2]")
        elif stripped.startswith("### "):
            if in_list:
                out.append("[/list]")
                in_list = False
            out.append(f"[h3]{convert_inline(stripped[4:])}[/h3]")
        elif stripped.startswith("> "):
            if in_list:
                out.append("[/list]")
                in_list = False
            out.append(convert_inline(stripped[2:]))
        elif stripped.startswith("- "):
            if not in_list:
                out.append("[list]")
                in_list = True
            out.append(f"[*]{convert_inline(stripped[2:])}")
        else:
            if in_list:
                out.append("[/list]")
                in_list = False
            conv = convert_inline(stripped)
            if conv:
                out.append(conv)

    if in_list:
        out.append("[/list]")
    return "\n".join(out).strip()


def validate_content_dir(content_dir: Path) -> list[tuple[str, int]]:
    """Enforce the strict notice-only allowlist on the staged content folder."""
    allowed = set(ALLOWED_CONTENT_FILES)
    found: list[tuple[str, int]] = []
    for path in sorted(content_dir.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(content_dir).as_posix()
        if path.suffix.lower() in FORBIDDEN_SUFFIXES:
            raise ValueError(f"Forbidden binary/script file in Workshop content: {rel}")
        if rel not in allowed:
            raise ValueError(
                f"Unexpected file in notice-only Workshop content: {rel} "
                f"(allowed: {', '.join(ALLOWED_CONTENT_FILES)})"
            )
        size = path.stat().st_size
        if size <= 0:
            raise ValueError(f"Empty file in Workshop content: {rel}")
        found.append((rel, size))

    found_names = {rel for rel, _ in found}
    missing = sorted(allowed - found_names)
    if missing:
        raise ValueError(f"Missing required Workshop content file(s): {', '.join(missing)}")
    return found


def validate_metadata(meta_path: Path) -> dict:
    meta = json.loads(meta_path.read_text(encoding="utf-8-sig"))
    required = (
        "name",
        "id",
        "version",
        "supported_game_version",
        "short_description",
        "tags",
        "relationships",
        "game_custom_data",
    )
    missing = [k for k in required if k not in meta]
    if missing:
        raise ValueError(f"metadata.json missing required field(s): {', '.join(missing)}")
    if not isinstance(meta["tags"], list) or not meta["tags"]:
        raise ValueError("metadata.json 'tags' must be a non-empty list")
    return meta


def build_staging_bundle(src_dir: Path, stage_dir: Path) -> tuple[Path, list[tuple[str, int]]]:
    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    stage_dir.mkdir(parents=True, exist_ok=True)

    for rel in ALLOWED_CONTENT_FILES:
        src = src_dir / rel
        if not src.is_file():
            raise FileNotFoundError(f"Missing required source file: {src}")
        dst = stage_dir / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)

    entries = validate_content_dir(stage_dir)
    return stage_dir, entries


def prepare_preview_file(src_preview: Path, out_dir: Path) -> Path:
    if not src_preview.is_file():
        raise FileNotFoundError(f"Missing preview image: {src_preview}")
    if src_preview.stat().st_size <= PREVIEW_MAX_BYTES:
        return src_preview

    from PIL import Image

    out_dir.mkdir(parents=True, exist_ok=True)
    out_jpg = out_dir / "preview.jpg"
    with Image.open(src_preview) as im:
        rgb = im.convert("RGB")
        for q in (92, 85, 78, 70):
            rgb.save(out_jpg, "JPEG", quality=q, optimize=True)
            if out_jpg.stat().st_size <= PREVIEW_MAX_BYTES:
                return out_jpg
    raise ValueError(
        f"Preview JPEG still exceeds {PREVIEW_MAX_BYTES} bytes even at quality=70"
    )


def discover_steam_api_dll(explicit_path: str | None) -> Path:
    candidates: list[Path] = []
    if explicit_path:
        candidates.append(Path(explicit_path))
    env_dll = os.environ.get("V3_STEAM_DLL")
    if env_dll:
        candidates.append(Path(env_dll))

    # Discover Steam libraries dynamically via registry (no hardcoded personal paths).
    if sys.platform == "win32":
        import winreg

        steam_roots: list[Path] = []
        for hive, subkey, value_name in (
            (winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam", "SteamPath"),
            (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\WOW6432Node\Valve\Steam", "InstallPath"),
            (winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Valve\Steam", "InstallPath"),
        ):
            try:
                with winreg.OpenKey(hive, subkey) as key:
                    val, _ = winreg.QueryValueEx(key, value_name)
                    if val:
                        steam_roots.append(Path(val))
            except OSError:
                continue

        libraries: list[Path] = []
        for root in steam_roots:
            libraries.append(root)
            vdf = root / "steamapps" / "libraryfolders.vdf"
            if vdf.is_file():
                try:
                    text = vdf.read_text(encoding="utf-8", errors="ignore")
                    for match in re.finditer(r'"path"\s+"([^"]+)"', text):
                        libraries.append(Path(match.group(1).replace("\\\\", "\\")))
                except OSError:
                    pass

        for lib in libraries:
            candidates.append(lib / "steamapps" / "common" / "Victoria 3" / "binaries" / "steam_api64_o.dll")
            candidates.append(lib / "steamapps" / "common" / "Victoria 3" / "binaries" / "steam_api64.dll")

    for candidate in candidates:
        if candidate.is_file():
            return candidate
    raise FileNotFoundError(
        "Steamworks DLL not found. Pass --steam-dll <path-to-steam_api64_o.dll> "
        "or set V3_STEAM_DLL."
    )


def resolve_workshop_id(explicit_id: int | None) -> int:
    if explicit_id is not None and explicit_id > 0:
        return explicit_id
    env_id = os.environ.get("V3_WORKSHOP_ID", "").strip()
    if env_id:
        return int(env_id)
    if WORKSHOP_ID_FILE.is_file():
        text = WORKSHOP_ID_FILE.read_text(encoding="utf-8").strip()
        if text:
            return int(text)
    return 0


def load_steam_api(dll_path: Path):
    os.environ["SteamAppId"] = str(APP_ID)
    os.environ["SteamGameId"] = str(APP_ID)
    dll = ctypes.CDLL(str(dll_path))

    dll.SteamAPI_Init.restype = c_bool
    dll.SteamAPI_Shutdown.restype = None
    dll.SteamAPI_RunCallbacks.restype = None
    dll.SteamAPI_GetHSteamUser.restype = c_int32
    dll.SteamAPI_GetHSteamPipe.restype = c_int32
    dll.SteamClient.restype = c_void_p

    dll.SteamInternal_FindOrCreateUserInterface.argtypes = [c_int32, c_char_p]
    dll.SteamInternal_FindOrCreateUserInterface.restype = c_void_p
    dll.SteamAPI_ISteamClient_GetISteamUtils.argtypes = [c_void_p, c_int32, c_char_p]
    dll.SteamAPI_ISteamClient_GetISteamUtils.restype = c_void_p

    dll.SteamAPI_ISteamUtils_IsAPICallCompleted.argtypes = [c_void_p, c_uint64, POINTER(c_bool)]
    dll.SteamAPI_ISteamUtils_IsAPICallCompleted.restype = c_bool
    dll.SteamAPI_ISteamUtils_GetAPICallResult.argtypes = [
        c_void_p, c_uint64, c_void_p, c_int32, c_int32, POINTER(c_bool),
    ]
    dll.SteamAPI_ISteamUtils_GetAPICallResult.restype = c_bool

    dll.SteamAPI_ISteamUGC_CreateItem.argtypes = [c_void_p, c_uint32, c_int32]
    dll.SteamAPI_ISteamUGC_CreateItem.restype = c_uint64
    dll.SteamAPI_ISteamUGC_StartItemUpdate.argtypes = [c_void_p, c_uint32, c_uint64]
    dll.SteamAPI_ISteamUGC_StartItemUpdate.restype = c_uint64
    dll.SteamAPI_ISteamUGC_SetItemUpdateLanguage.argtypes = [c_void_p, c_uint64, c_char_p]
    dll.SteamAPI_ISteamUGC_SetItemUpdateLanguage.restype = c_bool
    dll.SteamAPI_ISteamUGC_SetItemTitle.argtypes = [c_void_p, c_uint64, c_char_p]
    dll.SteamAPI_ISteamUGC_SetItemTitle.restype = c_bool
    dll.SteamAPI_ISteamUGC_SetItemDescription.argtypes = [c_void_p, c_uint64, c_char_p]
    dll.SteamAPI_ISteamUGC_SetItemDescription.restype = c_bool
    dll.SteamAPI_ISteamUGC_SetItemVisibility.argtypes = [c_void_p, c_uint64, c_int32]
    dll.SteamAPI_ISteamUGC_SetItemVisibility.restype = c_bool
    dll.SteamAPI_ISteamUGC_SetItemPreview.argtypes = [c_void_p, c_uint64, c_char_p]
    dll.SteamAPI_ISteamUGC_SetItemPreview.restype = c_bool
    dll.SteamAPI_ISteamUGC_SetItemContent.argtypes = [c_void_p, c_uint64, c_char_p]
    dll.SteamAPI_ISteamUGC_SetItemContent.restype = c_bool
    dll.SteamAPI_ISteamUGC_SetItemTags.argtypes = [c_void_p, c_uint64, POINTER(SteamParamStringArray_t)]
    dll.SteamAPI_ISteamUGC_SetItemTags.restype = c_bool
    dll.SteamAPI_ISteamUGC_SubmitItemUpdate.argtypes = [c_void_p, c_uint64, c_char_p]
    dll.SteamAPI_ISteamUGC_SubmitItemUpdate.restype = c_uint64
    dll.SteamAPI_ISteamUGC_GetItemUpdateProgress.argtypes = [
        c_void_p, c_uint64, POINTER(c_uint64), POINTER(c_uint64),
    ]
    dll.SteamAPI_ISteamUGC_GetItemUpdateProgress.restype = c_int32

    if not dll.SteamAPI_Init():
        raise RuntimeError("SteamAPI_Init() failed. Is Steam desktop client running and logged in?")

    h_user = dll.SteamAPI_GetHSteamUser()
    h_pipe = dll.SteamAPI_GetHSteamPipe()
    client = dll.SteamClient()
    ugc = dll.SteamInternal_FindOrCreateUserInterface(h_user, UGC_INTERFACE_VERSION)
    utils = dll.SteamAPI_ISteamClient_GetISteamUtils(client, h_pipe, UTILS_INTERFACE_VERSION)
    if not ugc or not utils:
        dll.SteamAPI_Shutdown()
        raise RuntimeError("Failed to bind ISteamUGC (v013) or ISteamUtils (v009)")
    return dll, ugc, utils


def create_workshop_item(dll, ugc, utils) -> int:
    api_call = dll.SteamAPI_ISteamUGC_CreateItem(ugc, APP_ID, 0)
    if not api_call:
        raise RuntimeError("CreateItem returned 0")
    t0 = time.monotonic()
    while True:
        dll.SteamAPI_RunCallbacks()
        failed = c_bool(False)
        if dll.SteamAPI_ISteamUtils_IsAPICallCompleted(utils, api_call, byref(failed)):
            if failed.value:
                raise RuntimeError("Steam CreateItem API call failed")
            res = CreateItemResult_t()
            io_failed = c_bool(False)
            ok = dll.SteamAPI_ISteamUtils_GetAPICallResult(
                utils, api_call, byref(res), ctypes.sizeof(res), 3403, byref(io_failed)
            )
            if not ok or io_failed.value:
                raise RuntimeError(f"GetAPICallResult(CreateItem) failed (ok={ok}, io_failed={io_failed.value})")
            if res.m_eResult != 1:
                raise RuntimeError(f"CreateItem returned EResult={res.m_eResult} (expected 1)")
            print(
                f"[CreateItem] PublishedFileId={res.m_nPublishedFileId} "
                f"(legal_required={res.m_bUserNeedsToAcceptWorkshopLegalAgreement})"
            )
            return int(res.m_nPublishedFileId)
        if time.monotonic() - t0 > 60:
            raise TimeoutError("CreateItem timed out after 60s")
        time.sleep(0.25)


def submit_update(
    dll,
    ugc,
    utils,
    file_id: int,
    content_dir: Path | None,
    changenote: str,
    tags: list[str],
    title: str | None = None,
    desc: str | None = None,
    lang: str | None = None,
    preview_file: Path | None = None,
    visibility: int | None = None,
) -> None:
    handle = dll.SteamAPI_ISteamUGC_StartItemUpdate(ugc, APP_ID, file_id)
    if not handle:
        raise RuntimeError(f"StartItemUpdate returned invalid handle for {file_id}")

    if lang and not dll.SteamAPI_ISteamUGC_SetItemUpdateLanguage(ugc, handle, lang.encode("utf-8")):
        raise RuntimeError(f"SetItemUpdateLanguage({lang}) failed")
    if title and not dll.SteamAPI_ISteamUGC_SetItemTitle(ugc, handle, title.encode("utf-8")):
        raise RuntimeError("SetItemTitle failed")
    if desc:
        bcount = len(desc.encode("utf-8"))
        if bcount > DESCRIPTION_MAX_UTF8_BYTES:
            raise ValueError(
                f"Description ({lang or 'default'}) is {bcount} UTF-8 bytes (> {DESCRIPTION_MAX_UTF8_BYTES})"
            )
        if not dll.SteamAPI_ISteamUGC_SetItemDescription(ugc, handle, desc.encode("utf-8")):
            raise RuntimeError("SetItemDescription failed")
    if visibility is not None and not dll.SteamAPI_ISteamUGC_SetItemVisibility(ugc, handle, visibility):
        raise RuntimeError(f"SetItemVisibility({visibility}) failed")
    if preview_file and not dll.SteamAPI_ISteamUGC_SetItemPreview(ugc, handle, str(preview_file).encode("utf-8")):
        raise RuntimeError(f"SetItemPreview({preview_file}) failed")
    if content_dir and not dll.SteamAPI_ISteamUGC_SetItemContent(ugc, handle, str(content_dir).encode("utf-8")):
        raise RuntimeError(f"SetItemContent({content_dir}) failed")
    if tags:
        arr = (c_char_p * len(tags))(*[t.encode("utf-8") for t in tags])
        param = SteamParamStringArray_t(m_ppStrings=arr, m_nNumStrings=len(tags))
        if not dll.SteamAPI_ISteamUGC_SetItemTags(ugc, handle, byref(param)):
            raise RuntimeError("SetItemTags failed")

    api_call = dll.SteamAPI_ISteamUGC_SubmitItemUpdate(ugc, handle, changenote.encode("utf-8"))
    if not api_call:
        raise RuntimeError("SubmitItemUpdate returned 0")

    last_status = -1
    t0 = time.monotonic()
    while True:
        dll.SteamAPI_RunCallbacks()
        b_proc = c_uint64(0)
        b_total = c_uint64(0)
        st = dll.SteamAPI_ISteamUGC_GetItemUpdateProgress(ugc, handle, byref(b_proc), byref(b_total))
        if st != last_status or (b_total.value > 0 and st == 3):
            pct = (100.0 * b_proc.value / b_total.value) if b_total.value else 0.0
            print(f"    [{file_id}] {UPDATE_STATUS_NAMES.get(st, st)} ({b_proc.value}/{b_total.value} B, {pct:.1f}%)")
            last_status = st

        failed = c_bool(False)
        if dll.SteamAPI_ISteamUtils_IsAPICallCompleted(utils, api_call, byref(failed)):
            if failed.value:
                raise RuntimeError(f"Steam API call failed for {file_id}")
            res = SubmitItemUpdateResult_t()
            io_failed = c_bool(False)
            ok = dll.SteamAPI_ISteamUtils_GetAPICallResult(
                utils, api_call, byref(res), ctypes.sizeof(res), 3404, byref(io_failed)
            )
            if not ok or io_failed.value:
                raise RuntimeError(f"GetAPICallResult failed (ok={ok}, io_failed={io_failed.value})")
            if res.m_eResult != 1:
                raise RuntimeError(f"Steam Workshop returned EResult={res.m_eResult} (expected 1)")
            print(f"    [{file_id}] SUCCESS (EResult=1, legal_required={res.m_bUserNeedsToAcceptWorkshopLegalAgreement})")
            return
        if time.monotonic() - t0 > 300:
            raise TimeoutError(f"Workshop upload timed out after 300s for {file_id}")
        time.sleep(0.25)


def load_changenote(workshop_dir: Path, explicit: str | None, lang: str) -> str:
    if explicit is not None:
        return explicit
    path = workshop_dir / ("CHANGENOTE_ZH.txt" if lang == "zh" else "CHANGENOTE_EN.txt")
    if path.is_file():
        return path.read_text(encoding="utf-8").strip()
    return ""


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Stage and publish the notice-only V3 Performance Steam Workshop item."
    )
    parser.add_argument("--workshop-dir", type=Path, default=WORKSHOP_DIR)
    parser.add_argument("--workshop-id", type=int, default=None, help="Existing PublishedFileId")
    parser.add_argument("--steam-dll", default=None, help="Path to steam_api64_o.dll / steam_api64.dll")
    parser.add_argument("--publish", action="store_true", help="Upload to Steam (default is dry-run)")
    parser.add_argument("--desc-only", action="store_true", help="Only update EN/ZH titles & descriptions")
    parser.add_argument("--sync-preview", action="store_true", help="Force re-upload of preview image")
    parser.add_argument(
        "--visibility",
        choices=tuple(VISIBILITY_MAP),
        default=None,
        help="Visibility (new items default to 'unlisted' for safe inspection before switching to 'public')",
    )
    parser.add_argument("--changenote", default=None, help="Plain-text changenote override")
    parser.add_argument("--changenote-lang", choices=("en", "zh"), default="en")
    args = parser.parse_args()

    wdir: Path = args.workshop_dir
    listing = json.loads((wdir / "listing.json").read_text(encoding="utf-8"))
    meta = validate_metadata(wdir / ".metadata" / "metadata.json")
    stage_dir, entries = build_staging_bundle(wdir, STAGING_DIR)
    preview_path = prepare_preview_file(wdir / "thumbnail.png", LOCAL_DIR / "workshop_preview")

    desc_en = md_to_steam_bbcode((wdir / "README.md").read_text(encoding="utf-8"))
    desc_zh = md_to_steam_bbcode((wdir / "README_CN.md").read_text(encoding="utf-8"))
    en_bytes = len(desc_en.encode("utf-8"))
    zh_bytes = len(desc_zh.encode("utf-8"))
    if en_bytes > DESCRIPTION_MAX_UTF8_BYTES:
        raise ValueError(f"EN BBCode exceeds {DESCRIPTION_MAX_UTF8_BYTES} UTF-8 bytes: {en_bytes}")
    if zh_bytes > DESCRIPTION_MAX_UTF8_BYTES:
        raise ValueError(f"ZH BBCode exceeds {DESCRIPTION_MAX_UTF8_BYTES} UTF-8 bytes: {zh_bytes}")

    file_id = resolve_workshop_id(args.workshop_id)
    changenote = load_changenote(wdir, args.changenote, args.changenote_lang)
    total_bytes = sum(sz for _, sz in entries)

    print(f"Workshop ID : {file_id or '(new item on --publish)'}")
    print(f"Mod ID      : {meta['id']} | v{meta['version']} | game={meta['supported_game_version']}")
    print(f"Tags        : {meta['tags']}")
    print(f"Title EN    : {listing['title_en']} ({len(listing['title_en'])} chars)")
    print(f"Title ZH    : {listing['title_zh']} ({len(listing['title_zh'])} chars)")
    print(f"Staged dir  : {stage_dir} ({len(entries)} files, {total_bytes / 1024:.1f} KB)")
    for rel, sz in entries:
        print(f"  - {rel} ({sz} B)")
    print(f"Preview     : {preview_path} ({preview_path.stat().st_size / 1024:.1f} KB)")
    print(f"BBCode EN   : {len(desc_en)} chars ({en_bytes} / {DESCRIPTION_MAX_UTF8_BYTES} UTF-8 B)")
    print(f"BBCode ZH   : {len(desc_zh)} chars ({zh_bytes} / {DESCRIPTION_MAX_UTF8_BYTES} UTF-8 B)")
    print(f"Changenote  : {len(changenote)} chars")

    if not args.publish:
        print("\nDRY-RUN complete. No Steam API call was made.")
        return 0

    if args.desc_only and not file_id:
        raise ValueError("--desc-only requires an existing --workshop-id or .local/workshop_id.txt")

    dll_path = discover_steam_api_dll(args.steam_dll)
    print(f"\nUsing Steamworks DLL: {dll_path}")
    dll, ugc, utils = load_steam_api(dll_path)
    try:
        is_new = False
        if not file_id:
            file_id = create_workshop_item(dll, ugc, utils)
            LOCAL_DIR.mkdir(parents=True, exist_ok=True)
            WORKSHOP_ID_FILE.write_text(f"{file_id}\n", encoding="utf-8")
            is_new = True

        visibility_value = None
        if args.visibility is not None:
            visibility_value = VISIBILITY_MAP[args.visibility]
        elif is_new:
            visibility_value = VISIBILITY_MAP["unlisted"]

        upload_content = None if args.desc_only else stage_dir
        upload_preview = preview_path if (is_new or args.sync_preview) else None

        submit_update(
            dll, ugc, utils,
            file_id=file_id,
            content_dir=upload_content,
            changenote="" if args.desc_only else changenote,
            tags=[] if args.desc_only else meta["tags"],
            title=listing["title_en"],
            desc=desc_en,
            lang="english",
            preview_file=upload_preview,
            visibility=visibility_value,
        )
        submit_update(
            dll, ugc, utils,
            file_id=file_id,
            content_dir=None,
            changenote="",
            tags=[],
            title=listing["title_zh"],
            desc=desc_zh,
            lang="schinese",
        )
        print(f"\nDone: https://steamcommunity.com/sharedfiles/filedetails/?id={file_id}")
    finally:
        dll.SteamAPI_Shutdown()
    return 0


if __name__ == "__main__":
    sys.exit(main())
