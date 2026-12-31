#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
v3_hist_smart_ai 纯 Python 零弹窗 Champion 版本快照归档与秒级无损回滚工具。

安全边界铁律：
1. 严格限制在 `plugins/v3_hist_smart_ai/` 目录内部操作；
2. 永远跳过并保护 `EXPERIMENT_LOG.md`（由 bench-runner 唯一执笔维护，备份与回滚均 100% 不触碰该文件）；
3. `manifest.json` 仅记录相对路径与 SHA-256，零本机隐私绝对路径写入。
"""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys
from typing import Any


TAG_RE = re.compile(r"^[a-zA-Z0-9][a-zA-Z0-9._-]{0,63}$")

PROTECTED_TOP_NAMES: frozenset[str] = frozenset({
    "EXPERIMENT_LOG.md",
    ".git",
    ".champions",
    "build",
    ".cache",
})

IGNORED_SUFFIXES: tuple[str, ...] = (
    ".o",
    ".obj",
    ".pdb",
    ".ilk",
    ".exp",
    ".lib",
    ".exe",
    ".pyc",
)


def _plugin_root() -> Path:
    return Path(__file__).resolve().parent.parent


def _champions_dir(root: Path) -> Path:
    return root / ".champions"


def _utc_now() -> str:
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _should_skip_rel(rel_posix: str) -> bool:
    parts = rel_posix.split("/")
    if not parts or parts[0] in PROTECTED_TOP_NAMES:
        return True
    if "__pycache__" in parts:
        return True
    name = parts[-1]
    if name == "EXPERIMENT_LOG.md":
        return True
    if name.startswith("telemetry_dump_") and name.endswith(".json"):
        return True
    low = name.lower()
    return any(low.endswith(sfx) for sfx in IGNORED_SUFFIXES)


def _collect_worktree_files(root: Path) -> list[tuple[str, Path]]:
    out: list[tuple[str, Path]] = []
    for p in sorted(root.rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(root).as_posix()
        if _should_skip_rel(rel):
            continue
        out.append((rel, p))
    return out


def cmd_save(root: Path, tag: str, note: str, set_champion: bool, force: bool) -> int:
    if not TAG_RE.match(tag):
        print(f"[错误] 非法快照标签名: {tag!r}", file=sys.stderr)
        return 1

    cdir = _champions_dir(root)
    snap_dir = cdir / tag
    if snap_dir.exists():
        if not force:
            print(f"[错误] 快照 '{tag}' 已存在（如需覆盖请加 --force）", file=sys.stderr)
            return 1
        shutil.rmtree(snap_dir)

    files_dir = snap_dir / "files"
    files_dir.mkdir(parents=True, exist_ok=True)

    entries: list[dict[str, Any]] = []
    dll_sha256 = ""

    for rel, src_path in _collect_worktree_files(root):
        dst_path = files_dir / rel
        dst_path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src_path, dst_path)
        digest = _sha256_file(dst_path)
        if rel == "native/v3_hist_smart_ai.dll":
            dll_sha256 = digest
        entries.append({
            "path": rel,
            "size": dst_path.stat().st_size,
            "sha256": digest,
        })

    manifest = {
        "schema_version": 1,
        "tag": tag,
        "created_utc": _utc_now(),
        "is_champion": bool(set_champion),
        "note": note,
        "dll_sha256": dll_sha256,
        "file_count": len(entries),
        "files": entries,
    }
    (snap_dir / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )

    if set_champion:
        cdir.mkdir(parents=True, exist_ok=True)
        (cdir / "latest_champion.txt").write_text(tag + "\n", encoding="utf-8")

    print(
        f"[快照已保存] tag={tag} champion={set_champion} files={len(entries)} "
        f"dll_sha256={dll_sha256[:16] if dll_sha256 else 'none'}"
    )
    return 0


def _resolve_tag(root: Path, tag: str | None) -> str:
    if tag:
        return tag
    ptr = _champions_dir(root) / "latest_champion.txt"
    if not ptr.is_file():
        raise FileNotFoundError("未指定 --tag 且尚无 latest_champion.txt 记录")
    val = ptr.read_text(encoding="utf-8").strip()
    if not val:
        raise ValueError("latest_champion.txt 为空")
    return val


def cmd_verify(root: Path, tag: str | None) -> int:
    resolved_tag = _resolve_tag(root, tag)
    snap_dir = _champions_dir(root) / resolved_tag
    man_path = snap_dir / "manifest.json"
    if not man_path.is_file():
        print(f"[错误] 找不到快照清单: {resolved_tag}", file=sys.stderr)
        return 1

    man = json.loads(man_path.read_text(encoding="utf-8"))
    expected: dict[str, str] = {item["path"]: item["sha256"] for item in man.get("files", [])}
    current: dict[str, str] = {rel: _sha256_file(p) for rel, p in _collect_worktree_files(root)}

    diffs: list[str] = []
    for rel, sha in sorted(expected.items()):
        if rel not in current:
            diffs.append(f"缺失: {rel}")
        elif current[rel] != sha:
            diffs.append(f"修改: {rel}")
    for rel in sorted(current.keys()):
        if rel not in expected:
            diffs.append(f"新增: {rel}")

    if diffs:
        print(f"[差异] 当前工作树与快照 '{resolved_tag}' 存在 {len(diffs)} 处不同:")
        for d in diffs:
            print(f"  - {d}")
        return 2

    print(f"[一致] 当前工作树与快照 '{resolved_tag}' ({len(expected)} 个文件) SHA-256 100% 一致。")
    return 0


def cmd_restore(root: Path, tag: str | None) -> int:
    resolved_tag = _resolve_tag(root, tag)
    snap_dir = _champions_dir(root) / resolved_tag
    man_path = snap_dir / "manifest.json"
    files_dir = snap_dir / "files"
    if not man_path.is_file() or not files_dir.is_dir():
        print(f"[错误] 快照 '{resolved_tag}' 不存在或不完整", file=sys.stderr)
        return 1

    man = json.loads(man_path.read_text(encoding="utf-8"))
    file_items: list[dict[str, Any]] = man.get("files", [])

    # 1) 还原前先全量校验快照归档自身完整性（Fail-Closed）
    for item in file_items:
        rel = item["path"]
        if _should_skip_rel(rel):
            print(f"[错误] 快照含受保护路径 '{rel}'，拒绝回滚", file=sys.stderr)
            return 1
        archived = files_dir / rel
        if not archived.is_file() or _sha256_file(archived) != item["sha256"]:
            print(f"[错误] 快照归档文件损坏或校验和不匹配: {rel}", file=sys.stderr)
            return 1

    expected_set = {item["path"] for item in file_items}

    # 2) 清理不在目标快照内的新增候选文件（严格跳过 EXPERIMENT_LOG.md 等受保护文件）
    removed = 0
    for rel, cur_path in _collect_worktree_files(root):
        if rel not in expected_set:
            cur_path.unlink()
            removed += 1

    # 3) 写回并逐文件核验 SHA-256
    restored = 0
    for item in file_items:
        rel = item["path"]
        src = files_dir / rel
        dst = root / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)
        if _sha256_file(dst) != item["sha256"]:
            print(f"[错误] 写回后 SHA-256 校验失败: {rel}", file=sys.stderr)
            return 1
        restored += 1

    print(
        f"[回滚完成] 已无损还原到快照 '{resolved_tag}' "
        f"(还原 {restored} 个文件，清理新增 {removed} 个文件；EXPERIMENT_LOG.md 未受触碰)"
    )
    return 0


def cmd_list(root: Path) -> int:
    cdir = _champions_dir(root)
    if not cdir.is_dir():
        print("[信息] 当前尚无已保存的快照。")
        return 0

    latest = ""
    ptr = cdir / "latest_champion.txt"
    if ptr.is_file():
        latest = ptr.read_text(encoding="utf-8").strip()

    snaps = sorted(p for p in cdir.iterdir() if p.is_dir() and (p / "manifest.json").is_file())
    if not snaps:
        print("[信息] 当前尚无已保存的快照。")
        return 0

    for s in snaps:
        man = json.loads((s / "manifest.json").read_text(encoding="utf-8"))
        mark = " [LATEST_CHAMPION]" if man["tag"] == latest else ""
        dll_short = man.get("dll_sha256", "")[:12] or "none"
        print(
            f"- {man['tag']}{mark} | {man.get('created_utc', '?')} | "
            f"files={man.get('file_count', 0)} | dll={dll_short} | {man.get('note', '')}"
        )
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="v3_hist_smart_ai Champion snapshot & instant rollback manager")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_save = sub.add_parser("save", help="Save current plugin state into .champions/<tag>")
    p_save.add_argument("--tag", required=True, type=str)
    p_save.add_argument("--note", default="", type=str)
    p_save.add_argument("--champion", action="store_true", help="Mark as active latest_champion")
    p_save.add_argument("--force", action="store_true", help="Overwrite existing tag if present")

    p_res = sub.add_parser("restore", help="Atomically rollback plugin state to <tag> (or latest_champion)")
    p_res.add_argument("--tag", default=None, type=str)

    p_ver = sub.add_parser("verify", help="Verify worktree matches <tag> (or latest_champion)")
    p_ver.add_argument("--tag", default=None, type=str)

    sub.add_parser("list", help="List all archived snapshots")

    args = parser.parse_args()
    root = _plugin_root()

    if args.cmd == "save":
        return cmd_save(root, args.tag, args.note, args.champion, args.force)
    if args.cmd == "restore":
        return cmd_restore(root, args.tag)
    if args.cmd == "verify":
        return cmd_verify(root, args.tag)
    if args.cmd == "list":
        return cmd_list(root)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
