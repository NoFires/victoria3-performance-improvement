# SPDX-License-Identifier: MIT
"""Read closed Victoria 3 error logs. No game, plugins or DLLs required.

The manager can ship independently. Keep the grouping rules in sync with
plugins/v3mf-script-errors/error_parser.c. Never serialize local_details.
"""
from __future__ import annotations

from collections import Counter
from dataclasses import dataclass, field
import json
from pathlib import Path
import re
import stat

MAX_INPUT = 64 * 1024 * 1024
MAX_BODY, MAX_ENTRIES, MAX_TEXT = 16384, 32768, 24 * 1024 * 1024
KINDS = ("脚本系统", "条件 Trigger", "效果 Effect", "作用域 Scope", "语法", "数据库",
         "界面与数据绑定", "本地化", "文件与资源", "其他")
_REASONS = (
    ("duplicate localization key", "duplicate_localization_key"),
    ("invalid scope", "invalid_scope"), ("event target", "event_target"),
    ("unknown trigger", "unknown_trigger"), ("unknown effect", "unknown_effect"),
    ("unexpected token", "unexpected_token"), ("could not open file", "cannot_open_file"),
    ("duplicate definition", "duplicate_definition"), ("script system error!", "script_system_error"),
)
_HEADER = re.compile(rb"^\[([0-9]{2}:[0-9]{2}:[0-9]{2})\](?:\[([^\]\r\n]{1,126})\]:)?")
_LOCATION = re.compile(
    r"""(?:^|[ \t\n'"(=\[])(?P<path>(?P<root>common|events|decisions|history|localization|gui|gfx|"""
    r"""map_data|map|music|sound|interface|input|scripted_effects)[/\\][^\x00-\x1f:*?"<>|]{1,1019}?"""
    r"""(?P<ext>\.(?:txt|gui|yml|gfx|asset|lua|dds|png|json|tga)))(?=$|[ \t\r\n:'",.)\]}])""",
    re.ASCII | re.I)
_LINE = re.compile(r"""(?::|[ \t,'"]*(?:near )?line:?)[ \t]*([0-9]+)""", re.ASCII | re.I)


def _classify(source: str, body: str) -> int:
    if "localiz" in source or "localis" in source or "duplicate localization key" in body:
        return 7
    if "lexer." in source or "persistent_reader." in source or "unexpected token" in body:
        return 4
    if "gui_" in source or "pdx_data_" in source or ".gui:" in body:
        return 6
    if "gfx_" in source or "could not open file" in body or "missing texture" in body:
        return 8
    if "scope" in body or "event target" in body:
        return 3
    if "script_system" in source and "script system error" in body:
        return 0
    if "trigger" in source or "trigger" in body:
        return 1
    if "effect" in source or "effect" in body:
        return 2
    if "database" in source or "database" in body or "duplicate definition" in body:
        return 5
    return 0 if "script" in source or "script error" in body else 9


def _locations(text: str, kind: int):
    match = re.search("script location:", text, re.ASCII | re.I)
    start = match.start() if match else 0
    for found in _LOCATION.finditer(text, start):
        path = found["path"].replace("\\", "/")
        if len(path.encode()) >= 1024:
            continue
        for segment in path.split("/"):
            stem = segment.split(".", 1)[0].lower()
            if (not segment or segment.startswith(" ") or segment.endswith((" ", ".")) or
                    stem in ("con", "prn", "aux", "nul") or
                    (len(stem) == 4 and stem[:3] in ("com", "lpt"))):
                return
        line = _LINE.match(text, found.end())
        digits = line[1].lstrip("0") if line else ""
        number = int(digits) if 0 < len(digits) <= 10 else 0
        yield path, found["root"].lower(), found["ext"].lower(), number if number <= 0x7fffffff else 0
        if kind != 7:
            return


def _fingerprint(path: Path) -> tuple[int, ...]:
    info = path.lstat()
    if (not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or
            getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
        raise ValueError("仅支持普通本地日志文件")
    return info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns


def _segments(path: Path, single: bool):
    if str(path).startswith(("\\\\", "//")) or ".." in path.parts:
        raise ValueError("请选择本地日志文件或目录")
    path = path.absolute()
    folder = path.parent if single else path
    for directory in (*reversed(folder.parents), folder):
        st = directory.lstat()
        if not stat.S_ISDIR(st.st_mode) or getattr(st, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError("日志目录不能含链接或重解析点")
    if single:
        if path.suffix.lower() != ".log" or ":" in path.name:
            raise ValueError("单文件模式只读取 .log 文件")
        return [(0, path, _fingerprint(path))]
    segments = []
    for n in range(5, -1, -1):
        item = path / (f"error.{n}.log" if n else "error.log")
        try:
            segments.append((n, item, _fingerprint(item)))
        except FileNotFoundError:
            pass
    if not segments:
        raise ValueError("目录中没有 error.log 或 error.1.log 至 error.5.log")
    return segments


def _records(stream, limit):
    """Yield a timestamp, engine source and normalized body, or None for invalid input."""
    timestamp = None
    source = b""
    body = bytearray()
    bad = False
    def readline():
        return stream.readline(min(MAX_BODY + 1, limit - stream.tell()))

    while raw := readline():
        oversized = len(raw.rstrip(b"\n")) >= MAX_BODY
        if oversized and not raw.endswith(b"\n"):
            while chunk := readline():
                if chunk.endswith(b"\n"):
                    break
        raw = raw.removeprefix(b"\xef\xbb\xbf").rstrip(b" \t\r\n")
        header = _HEADER.match(raw)
        if header:
            if timestamp:
                yield None if bad else (timestamp, source, bytes(body))
            timestamp = header[1].decode("ascii")
            source = header[2] or b""
            if source and b":" not in source:
                raw, source = raw[10:], b""
            else:
                raw = raw[header.end():]
            body.clear()
            bad = False
        raw = raw.lstrip(b" \t")
        if not timestamp:
            if raw or oversized:
                yield None
            continue
        if oversized or b"\0" in raw or b"\0" in source or len(body) + len(raw) + bool(body and raw) >= MAX_BODY:
            bad = True
        if raw and not bad:
            if body:
                body.append(10)
            body.extend(raw)
    if timestamp:
        yield None if bad else (timestamp, source, bytes(body))


@dataclass
class Analysis:
    summary: dict
    entries: list[dict] = field(default_factory=list)
    local_details: dict[int, tuple[str, str, str]] = field(default_factory=dict, repr=False)

    def render(self, fmt: str) -> str:
        """Only summary counters, fixed tokens, timestamps and opaque file IDs are public."""
        s = self.summary
        if fmt == "json":
            return json.dumps({**s, "entries": self.entries}, ensure_ascii=False, indent=2) + "\n"
        lines = ["# V3MF 脚本错误离线分析", "",
                 f"读取 {s['segments']} 段日志，共 {s['records']} 次，归为 {s['distinct']} 条。"
                 f"另有过滤摘要 {s['filter_summaries']} 条。", "",
                 f"缺段 {s['gaps']}，无效 {s['invalid']}，编码修复 {s['repaired']}，超限 {s['untracked']}。",
                 "只统计已写入的记录。文件编号仅在本次分析有效。"]
        if s["full_at_start"]:
            lines.append("轮转分段已满，可能缺失更早记录。")
        lines.extend(["", " · ".join(f"{k} {v} 次" for k, v in s["categories"].items()), "",
                      "| 编号 | 类型 | 诊断 | 路径 | 第二路径 | 行号 | 次数 | 首次 | 最近 |",
                      "|---|---|---|---|---|---:|---:|---|---|"])
        for e in self.entries:
            lines.append(f"| E{e['id']} | {e['type']} | {e['reason']} | {e['path']} | {e['other_path']} | "
                         f"{e['line']} | {e['count']} | {e['first']} | {e['last']} |")
        return "\n".join(lines) + "\n"


def analyze(path: Path, *, single: bool = False, local: bool = False) -> Analysis:
    """Read a bounded set once. Fail closed on a rotation or a concurrent edit."""
    try:
        segments = _segments(path, single)
        if sum(info[2] for _, _, info in segments) > MAX_INPUT:
            raise ValueError("输入总量超过 64 MiB，请选择单份较小的日志")
        s = dict(schema=1, source="disk", segments=len(segments), records=0, distinct=0,
                 gaps=segments[0][0]+1-len(segments), full_at_start=len(segments)==6,
                 invalid=0, repaired=0, untracked=0, filter_summaries=0)
        result = Analysis(s)
        grouped, aliases = {}, {}
        counts = Counter()
        used = 0
        for _, file, info in segments:
            with file.open("rb") as stream:
                for record in _records(stream, info[2]):
                    if record is None:
                        s["invalid"] += 1
                        continue
                    timestamp, engine, raw = record
                    try:
                        origin = engine.decode("utf-8")
                    except UnicodeError:
                        s["invalid"] += 1
                        continue
                    try:
                        text = raw.decode("utf-8")
                    except UnicodeError:
                        text = raw.decode("utf-8", errors="replace")
                        raw = text.encode("utf-8")
                        if len(raw) >= MAX_BODY:
                            s["invalid"] += 1
                            continue
                        s["repaired"] += 1
                    if raw.startswith(b"[v3perf log_filter] suppressed="):
                        s["filter_summaries"] += 1
                        continue
                    s["records"] += 1
                    key = engine, raw
                    if key not in grouped:
                        size = len(engine)+len(raw)+2
                        if len(grouped) >= MAX_ENTRIES or used + size > MAX_TEXT:
                            s["untracked"] += 1
                            continue
                        lower = text.lower()
                        kind = _classify(origin, lower)
                        reason = next((code for phrase, code in _REASONS if phrase in lower), "other")
                        paths = []
                        no_space = False
                        for name, folder, suffix, line in _locations(text, kind):
                            if name not in aliases:
                                if len(aliases) >= MAX_ENTRIES or used+len(name.encode())+1 > MAX_TEXT:
                                    no_space = True
                                    break
                                aliases[name] = len(aliases)+1
                                used += len(name.encode())+1
                            paths.append((aliases[name], f"{folder}/F{aliases[name]}{suffix}", line, name))
                            if len(paths)==2:
                                break
                        if no_space or used + size > MAX_TEXT:
                            s["untracked"] += 1
                            continue
                        used += size
                        if len(paths) == 2 and not paths[0][2] and (paths[1][2] or paths[1][0] < paths[0][0]):
                            paths.reverse()
                        primary = paths[0] if paths else (0, "-", 0, "")
                        eid = len(grouped)+1
                        grouped[key] = dict(id=eid, type=KINDS[kind], reason=reason, path=primary[1],
                                            other_path=paths[1][1] if len(paths)>1 else "-",
                                            line=primary[2], count=0, first=timestamp)
                        if local:
                            result.local_details[eid] = (primary[3], origin, text)
                    entry = grouped[key]
                    counts[entry["type"]] += 1
                    entry["count"] += 1
                    entry["last"] = timestamp
                if stream.tell() != info[2]:
                    raise ValueError("读取期间日志发生变化，请在退出游戏后重试")
        if segments != _segments(path, single):
            raise ValueError("日志已修改或轮转，请在退出游戏后重试")
    except OSError:
        raise ValueError("无法读取日志，请检查所选目录或文件") from None
    s["distinct"] = len(grouped)
    s["categories"] = {k: counts[k] for k in KINDS if counts[k]}
    result.entries = sorted(grouped.values(), key=lambda e: (-e["count"], e["id"]))
    return result


def save_report(path: Path, text: str) -> None:
    """Create a new file only, including if the selected destination is a log."""
    try:
        with path.open("x", encoding="utf-8", newline="\n") as output:
            output.write(text)
    except FileExistsError:
        raise ValueError("报告已存在，请使用新的文件名") from None
    except OSError:
        raise ValueError("无法保存报告，请检查目标目录") from None


def add_tab(notebook, default_logs: Path) -> None:
    """All file reading happens on demand, outside Tk's UI thread."""
    import queue
    import threading
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk

    tab = ttk.Frame(notebook, padding=10)
    notebook.add(tab, text="脚本错误")
    source = tk.StringVar(tab, value=str(default_logs))
    status = tk.StringVar(tab, value="选择游戏 logs 目录或单份日志，退出游戏后再分析。仅手动导出脱敏报告。")
    category = tk.StringVar(tab, value="全部分类")
    result = None
    selected = []
    page = 0
    size = 100

    bar = ttk.Frame(tab)
    bar.pack(fill="x")
    ttk.Entry(bar, textvariable=source).pack(side="left", fill="x", expand=True, padx=(0, 6))

    def choose(single):
        value = (filedialog.askopenfilename(parent=tab, title="选择错误日志", filetypes=[("日志", "*.log")])
                 if single else filedialog.askdirectory(parent=tab, title="选择包含 error.log 的目录"))
        if value:
            source.set(value)

    ttk.Button(bar, text="选目录", command=lambda: choose(False)).pack(side="left")
    ttk.Button(bar, text="选文件", command=lambda: choose(True)).pack(side="left")
    run = ttk.Button(bar, text="离线分析")
    run.pack(side="left", padx=(6, 0))
    ttk.Label(tab, textvariable=status, padding=(0, 8), wraplength=790).pack(fill="x")
    tools = ttk.Frame(tab)
    tools.pack(fill="x", pady=(0, 6))
    combo = ttk.Combobox(tools, textvariable=category, state="readonly", width=19, values=["全部分类"])
    combo.pack(side="left")
    tree = ttk.Treeview(tab, columns=("kind", "count", "file", "line", "time"), show="headings", height=7, selectmode="browse")
    for col, title, width in zip(tree["columns"], ("类型", "次数", "脚本文件（本机）", "行号", "最近"), (150, 75, 390, 66, 92)):
        tree.heading(col, text=title, anchor="w")
        tree.column(col, width=width, minwidth=48, stretch=col=="file", anchor="w")
    scrollbar = ttk.Scrollbar(tab, orient="vertical", command=tree.yview)
    tree.configure(yscrollcommand=scrollbar.set)
    scrollbar.pack(side="right", fill="y")
    tree.pack(side="left", fill="both", expand=True)
    page_text = tk.StringVar(tab)

    def display(n):
        nonlocal page
        page = n
        tree.delete(*tree.get_children())
        for e in selected[page*size:(page+1)*size]:
            name = result.local_details[e["id"]][0]
            tree.insert("", "end", iid=str(e["id"]), values=(e["type"], e["count"], name or "—", e["line"] or "—", e["last"]))
        page_text.set(f"{page+1} / {max(1, (len(selected)+size-1)//size)} 页")
        prev.configure(state="normal" if page else "disabled")
        nxt.configure(state="normal" if (page+1)*size < len(selected) else "disabled")

    def filtering(_event=None):
        nonlocal selected
        selected = [e for e in result.entries if category.get() in ("全部分类", e["type"])] if result else []
        display(0)

    def details(_event=None):
        ids = tree.selection()
        if not result or not ids:
            return
        name, origin, text = result.local_details[int(ids[0])]
        window = tk.Toplevel(tab)
        window.title("本机错误详情")
        window.geometry("720x380")
        ttk.Label(window, text="包含未脱敏的原始信息，请勿直接分享。", padding=8).pack(anchor="w")
        box = tk.Text(window, wrap="word", padx=10, pady=8)
        scroll = ttk.Scrollbar(window, command=box.yview)
        box.configure(yscrollcommand=scroll.set)
        scroll.pack(side="right", fill="y")
        box.pack(fill="both", expand=True)
        box.insert("1.0", f"{name or '未定位文件'}\n{origin}\n\n{text}")
        box.configure(state="disabled")

    def export():
        if not result:
            return
        name = filedialog.asksaveasfilename(parent=tab, title="将全部条目导出为新文件", defaultextension=".json",
                                           filetypes=[("JSON", "*.json"), ("Markdown", "*.md")])
        if name:
            try:
                save_report(Path(name), result.render("json" if name.lower().endswith(".json") else "markdown"))
                messagebox.showinfo("已导出", "已保存全部条目的脱敏报告。分享前请检查内容。", parent=tab)
            except ValueError as exc:
                messagebox.showerror("未导出", str(exc), parent=tab)

    prev = ttk.Button(tools, text="上一页", command=lambda: display(page-1))
    prev.pack(side="left", padx=(8, 0))
    ttk.Label(tools, textvariable=page_text, padding=(8, 0)).pack(side="left")
    nxt = ttk.Button(tools, text="下一页", command=lambda: display(page+1))
    nxt.pack(side="left")
    save = ttk.Button(tools, text="导出全部 · 脱敏", command=export, state="disabled")
    save.pack(side="right")
    ttk.Button(tools, text="本机详情", command=details).pack(side="right", padx=6)
    combo.bind("<<ComboboxSelected>>", filtering)
    tree.bind("<Double-1>", details)
    tree.bind("<Return>", details)
    display(0)

    def clear(*_args):
        nonlocal result
        result = None
        save.configure(state="disabled")
        category.set("全部分类")
        combo.configure(values=["全部分类"])
        filtering()
        status.set("点击离线分析，仅读取所选日志。")

    def start():
        chosen = source.get().strip()
        if not chosen:
            status.set("请先选择日志目录或文件。")
            return
        clear()
        run.configure(state="disabled")
        status.set("正在读取日志…")
        done = queue.SimpleQueue()

        def worker():
            try:
                done.put(analyze(Path(chosen), single=chosen.lower().endswith(".log"), local=True))
            except ValueError as exc:
                done.put(str(exc))
            except Exception:
                done.put("读取失败，请检查日志格式和权限。")

        def finish():
            nonlocal result
            try:
                data = done.get_nowait()
            except queue.Empty:
                tab.after(40, finish)
                return
            run.configure(state="normal")
            if source.get().strip() != chosen:
                return
            if isinstance(data, str):
                status.set(data)
                return
            result = data
            s = data.summary
            combo.configure(values=["全部分类", *s["categories"]])
            status.set(f"{s['segments']} 段 · {s['records']} 次 · {s['distinct']} 条    "
                       f"过滤摘要 {s['filter_summaries']}    缺段 {s['gaps']}    无效 {s['invalid']}    "
                       f"修复 {s['repaired']}    超限 {s['untracked']}    "
                       + ("轮转已满，可能缺少更早记录。" if s["full_at_start"] else "按落盘记录计数。"))
            save.configure(state="normal")
            filtering()

        threading.Thread(target=worker, daemon=True).start()
        tab.after(40, finish)

    source.trace_add("write", clear)
    run.configure(command=start)
