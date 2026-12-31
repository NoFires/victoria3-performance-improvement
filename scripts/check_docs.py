"""Validate local documentation links, release metadata and benchmark summaries."""
import argparse
import re
from decimal import Decimal, ROUND_HALF_UP
from pathlib import Path
from urllib.parse import unquote, urlsplit

from github_slugger import GithubSlugger
from markdown_it import MarkdownIt

from release_notes import ROOT, render


def read(name):
    return (ROOT / name).read_text(encoding="utf-8")


def check_links():
    parser = MarkdownIt().enable("table")
    pages = [*ROOT.glob("*.md"), *(ROOT / "docs").rglob("*.md"),
             *(ROOT / ".github").rglob("*.md"),
             *(ROOT / "src/framework").glob("*.md"), *(ROOT / "src/framework/docs").glob("*.md")]
    anchors, links = {}, {}
    for page in pages:
        slugger = GithubSlugger()
        anchors[page], links[page] = set(), set()
        tokens = parser.parse(read(page))
        for i, token in enumerate(tokens):
            if token.type == "heading_open":
                title = "".join(t.content for t in tokens[i+1].children
                                if t.type in ("text", "code_inline"))
                anchors[page].add(slugger.slug(title))
            for child in token.children or ():
                url = child.attrGet("href") or child.attrGet("src")
                if url and not urlsplit(url).scheme:
                    links[page].add(unquote(url))
    for page, urls in links.items():
        for url in urls:
            filename, _, fragment = url.partition("#")
            target = (page.parent / filename).resolve() if filename else page
            if not target.is_relative_to(ROOT) or not target.exists() or (
                    fragment and fragment not in anchors.get(target, ())):
                raise ValueError(f"{page.relative_to(ROOT)}: broken link {url}")
        if page.name.endswith(".en.md") or page.parent == ROOT / "docs/en":
            source = (page.parent.parent / page.name if page.parent.name == "en"
                      else page.with_name(page.name.replace(".en.md", ".md")))
            for a, b in ((source, page), (page, source)):
                if not any((a.parent / u).resolve() == b for u in links[a]):
                    raise ValueError(f"Missing language switch: {a.name} -> {b.name}")
    print(f"Checked {len(pages)} Markdown files")


def metrics():
    block = read("docs/RESULTS.md").split("## 百年稳定性测试", 1)[0]
    rows = []
    for row in block.splitlines():
        if not row.startswith("| **"):
            continue
        cells = row.split("|")
        scenario = re.fullmatch(r"\*\*(\d{4}) · (.+?)\*\* / (.+?)（(.+?)，.+", cells[1].strip())
        if not scenario:
            raise ValueError(f"Expected a bilingual scenario and mod names: {cells[1]}")
        year, zh, en, mods = scenario.groups()
        base, tuned, speed = re.findall(r"\d+\.\d+", cells[2])
        elapsed = " → ".join(str(Decimal(n).quantize(Decimal(".01"), ROUND_HALF_UP))
                             for n in (base, tuned))
        rate = re.search(r"(\d+\.\d+ → \d+\.\d+) d/s", cells[3])[1]
        weekly, peak = [re.search(r"\d+\.\d+ → \d+\.\d+", c)[0] for c in cells[5:7]]
        cpu = re.search(r"-?\d+\.\d+%", cells[7])[0]
        titles = [f"**{year} · {label}**<br>{mods}" for label in (zh, en)]
        rows.append((titles, f"`{elapsed}`", f"**{speed}×**", f"`{rate}`",
                     f"`{weekly}`", f"`{peak}`", f"**{cpu}**"))
    if not rows:
        raise ValueError("No benchmark results found")
    return rows


def summary(name, rows, sync):
    original = read(name)
    lang = int(name == "README.en.md")
    headers = [
        "存档与 Mod | 总耗时（秒） | 加速比 | 推进速度（天/秒） | 周结算日均耗时（秒） | 周结算日峰值（秒） | CPU 周期变化",
        "Save and mods | Elapsed (s) | Speedup | Game days/s | Weekly update day avg. (s) | Weekly update day peak (s) | CPU cycle change",
    ]
    lines = [f"| {headers[lang]} |", "|---|---:|---:|---:|---:|---:|---:|"]
    for titles, *values in rows:
        lines.append("| " + " | ".join([titles[lang], *values]) + " |")
    start, end = "<!-- benchmarks:start -->", "<!-- benchmarks:end -->"
    if original.count(start) != 1 or original.count(end) != 1:
        raise ValueError(f"{name}: missing or duplicate benchmark markers")
    i = original.index(start) + len(start)
    j = original.index(end, i)
    result = original[:i] + "\n\n" + "\n".join(lines) + "\n\n" + original[j:]
    if result != original:
        if not sync:
            raise ValueError(f"{name}: run python scripts/check_docs.py --sync")
        (ROOT / name).write_text(result, encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sync", action="store_true", help="Refresh README benchmark summaries")
    parser.add_argument("--tag", help="Check release tag against the native version")
    args = parser.parse_args()
    version = re.search(r'kPatchVersion = "([^"]+)"', read("src/shared/build_id_parse.hpp"))[1]
    if args.tag and args.tag != version:
        raise ValueError(f"Tag {args.tag} differs from runtime version {version}")
    render(version, "preview.zip", "owner/repo")
    bits = re.search(r"uint64_t player = ([^;]+);", read("src/performance/scheduling/features.hpp"))[1]
    count = len(bits.split("|"))
    rows = metrics()
    for name, label in (("README.md", "项生产特性"), ("README.en.md", "features")):
        if f"**{count} {label}**" not in read(name):
            raise ValueError(f"{name}: expected {count} default features")
        summary(name, rows, args.sync)
    check_links()
    print(f"{version}, {count} default features, {len(rows)} benchmark summaries per language")


if __name__ == "__main__":
    main()
