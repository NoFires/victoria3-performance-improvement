"""Validate local documentation links, release metadata and benchmark summaries."""
import argparse
import re
from decimal import Decimal, ROUND_HALF_UP
from pathlib import Path
from urllib.parse import unquote, urlsplit

try:
    from markdown_it import MarkdownIt
except ImportError:
    MarkdownIt = None

try:
    from github_slugger import GithubSlugger as _ExternalGithubSlugger
except (ImportError, UnicodeEncodeError):
    # github-slugger==0.0.3 embeds raw surrogate literals in regex.py, which
    # raises UnicodeEncodeError on Python 3.13+. Fall back to the exact
    # surrogate-free integer-range port below without changing requirements.
    _ExternalGithubSlugger = None

from release_notes import ROOT, render


# Exact BMP / UTF-16 surrogate removal tables matching github-slugger==0.0.3
# (pure ASCII hex ranges so Python 3.13+ never compiles raw surrogate literals).
_SLUG_SINGLE_HEX = (
    "0-1F,21-2C,2E,2F,3A-40,5B-5E,60,7B-A9,AB-B4,B6-B9,BB-BF,D7,F7,2C2-2C5,2D2-2DF,2E5-2EB,2ED,"
    "2EF-2FF,375,378,379,37E,380-385,387,38B,38D,3A2,3F6,482,530,557,558,55A-55F,589-590,5BE,"
    "5C0,5C3,5C6,5C8-5CF,5EB-5EE,5F3-60F,61B-61F,66A-66D,6D4,6DD,6DE,6E9,6FD,6FE,700-70F,74B,"
    "74C,7B2-7BF,7F6-7F9,7FB,7FC,7FE,7FF,82E-83F,85C-85F,86B-89F,8B5,8C8-8D2,8E2,964,965,970,"
    "984,98D,98E,991,992,9A9,9B1,9B3-9B5,9BA,9BB,9C5,9C6,9C9,9CA,9CF-9D6,9D8-9DB,9DE,9E4,9E5,"
    "9F2-9FB,9FD,9FF,A00,A04,A0B-A0E,A11,A12,A29,A31,A34,A37,A3A,A3B,A3D,A43-A46,A49,A4A,"
    "A4E-A50,A52-A58,A5D,A5F-A65,A76-A80,A84,A8E,A92,AA9,AB1,AB4,ABA,ABB,AC6,ACA,ACE,ACF,"
    "AD1-ADF,AE4,AE5,AF0-AF8,B00,B04,B0D,B0E,B11,B12,B29,B31,B34,B3A,B3B,B45,B46,B49,B4A,"
    "B4E-B54,B58-B5B,B5E,B64,B65,B70,B72-B81,B84,B8B-B8D,B91,B96-B98,B9B,B9D,BA0-BA2,BA5-BA7,"
    "BAB-BAD,BBA-BBD,BC3-BC5,BC9,BCE,BCF,BD1-BD6,BD8-BE5,BF0-BFF,C0D,C11,C29,C3A-C3C,C45,C49,"
    "C4E-C54,C57,C5B-C5F,C64,C65,C70-C7F,C84,C8D,C91,CA9,CB4,CBA,CBB,CC5,CC9,CCE-CD4,CD7-CDD,"
    "CDF,CE4,CE5,CF0,CF3-CFF,D0D,D11,D45,D49,D4F-D53,D58-D5E,D64,D65,D70-D79,D80,D84,D97-D99,"
    "DB2,DBC,DBE,DBF,DC7-DC9,DCB-DCE,DD5,DD7,DE0-DE5,DF0,DF1,DF4-E00,E3B-E3F,E4F,E5A-E80,E83,"
    "E85,E8B,EA4,EA6,EBE,EBF,EC5,EC7,ECE,ECF,EDA,EDB,EE0-EFF,F01-F17,F1A-F1F,F2A-F34,F36,F38,"
    "F3A-F3D,F48,F6D-F70,F85,F98,FBD-FC5,FC7-FFF,104A-104F,109E,109F,10C6,10C8-10CC,10CE,10CF,"
    "10FB,1249,124E,124F,1257,1259,125E,125F,1289,128E,128F,12B1,12B6,12B7,12BF,12C1,12C6,12C7,"
    "12D7,1311,1316,1317,135B,135C,1360-137F,1390-139F,13F6,13F7,13FE-1400,166D,166E,1680,"
    "169B-169F,16EB-16ED,16F9-16FF,170D,1715-171F,1735-173F,1754-175F,176D,1771,1774-177F,"
    "17D4-17D6,17D8-17DB,17DE,17DF,17EA-180A,180E,180F,181A-181F,1879-187F,18AB-18AF,18F6-18FF,"
    "191F,192C-192F,193C-1945,196E,196F,1975-197F,19AC-19AF,19CA-19CF,19DA-19FF,1A1C-1A1F,1A5F,"
    "1A7D,1A7E,1A8A-1A8F,1A9A-1AA6,1AA8-1AAF,1AC1-1AFF,1B4C-1B4F,1B5A-1B6A,1B74-1B7F,1BF4-1BFF,"
    "1C38-1C3F,1C4A-1C4C,1C7E,1C7F,1C89-1C8F,1CBB,1CBC,1CC0-1CCF,1CD3,1CFB-1CFF,1DFA,1F16,1F17,"
    "1F1E,1F1F,1F46,1F47,1F4E,1F4F,1F58,1F5A,1F5C,1F5E,1F7E,1F7F,1FB5,1FBD,1FBF-1FC1,1FC5,"
    "1FCD-1FCF,1FD4,1FD5,1FDC-1FDF,1FED-1FF1,1FF5,1FFD-203E,2041-2053,2055-2070,2072-207E,"
    "2080-208F,209D-20CF,20F1-2101,2103-2106,2108,2109,2114,2116-2118,211E-2123,2125,2127,2129,"
    "212E,213A,213B,2140-2144,214A-214D,214F-215F,2189-24B5,24EA-2BFF,2C2F,2C5F,2CE5-2CEA,"
    "2CF4-2CFF,2D26,2D28-2D2C,2D2E,2D2F,2D68-2D6E,2D70-2D7E,2D97-2D9F,2DA7,2DAF,2DB7,2DBF,2DC7,"
    "2DCF,2DD7,2DDF,2E00-2E2E,2E30-3004,3008-3020,3030,3036,3037,303D-3040,3097,3098,309B,309C,"
    "30A0,30FB,3100-3104,3130,318F-319F,31C0-31EF,3200-33FF,4DC0-4DFF,9FFD-9FFF,A48D-A4CF,A4FE,"
    "A4FF,A60D-A60F,A62C-A63F,A673,A67E,A6F2-A716,A720,A721,A789,A78A,A7C0,A7C1,A7CB-A7F4,"
    "A828-A82B,A82D-A83F,A874-A87F,A8C6-A8CF,A8DA-A8DF,A8F8-A8FA,A8FC,A92E,A92F,A954-A95F,"
    "A97D-A97F,A9C1-A9CE,A9DA-A9DF,A9FF,AA37-AA3F,AA4E,AA4F,AA5A-AA5F,AA77-AA79,AAC3-AADA,AADE,"
    "AADF,AAF0,AAF1,AAF7-AB00,AB07,AB08,AB0F,AB10,AB17-AB1F,AB27,AB2F,AB5B,AB6A-AB6F,ABEB,ABEE,"
    "ABEF,ABFA-ABFF,D7A4-D7AF,D7C7-D7CA,D7FC-D7FF,E000-F8FF,FA6E,FA6F,FADA-FAFF,FB07-FB12,"
    "FB18-FB1C,FB29,FB37,FB3D,FB3F,FB42,FB45,FBB2-FBD2,FD3E-FD4F,FD90,FD91,FDC8-FDEF,FDFC-FDFF,"
    "FE10-FE1F,FE30-FE32,FE35-FE4C,FE50-FE6F,FE75,FEFD-FF0F,FF1A-FF20,FF3B-FF3E,FF40,FF5B-FF65,"
    "FFBF-FFC1,FFC8,FFC9,FFD0,FFD1,FFD8,FFD9,FFDD-FFFF"
)

_SLUG_MULTI_HEX = (
    (
        "D800",
        "DC0C,DC27,DC3B,DC3E,DC4E,DC4F,DC5E-DC7F,DCFB-DD3F,DD75-DDFC,DDFE-DE7F,DE9D-DE9F,"
        "DED1-DEDF,DEE1-DEFF,DF20-DF2C,DF4B-DF4F,DF7B-DF7F,DF9E,DF9F,DFC4-DFC7,DFD0,DFD6-DFFF",
    ),
    (
        "D801",
        "DC9E,DC9F,DCAA-DCAF,DCD4-DCD7,DCFC-DCFF,DD28-DD2F,DD64-DDFF,DF37-DF3F,DF56-DF5F,"
        "DF68-DFFF",
    ),
    (
        "D802",
        "DC06,DC07,DC09,DC36,DC39-DC3B,DC3D,DC3E,DC56-DC5F,DC77-DC7F,DC9F-DCDF,DCF3,"
        "DCF6-DCFF,DD16-DD1F,DD3A-DD7F,DDB8-DDBD,DDC0-DDFF,DE04,DE07-DE0B,DE14,DE18,DE36,"
        "DE37,DE3B-DE3E,DE40-DE5F,DE7D-DE7F,DE9D-DEBF,DEC8,DEE7-DEFF,DF36-DF3F,DF56-DF5F,"
        "DF73-DF7F,DF92-DFFF",
    ),
    (
        "D803",
        "DC49-DC7F,DCB3-DCBF,DCF3-DCFF,DD28-DD2F,DD3A-DE7F,DEAA,DEAD-DEAF,DEB2-DEFF,"
        "DF1D-DF26,DF28-DF2F,DF51-DFAF,DFC5-DFDF,DFF7-DFFF",
    ),
    (
        "D804",
        "DC47-DC65,DC70-DC7E,DCBB-DCCF,DCE9-DCEF,DCFA-DCFF,DD35,DD40-DD43,DD48-DD4F,DD74,"
        "DD75,DD77-DD7F,DDC5-DDC8,DDCD,DDDB,DDDD-DDFF,DE12,DE38-DE3D,DE3F-DE7F,DE87,DE89,"
        "DE8E,DE9E,DEA9-DEAF,DEEB-DEEF,DEFA-DEFF,DF04,DF0D,DF0E,DF11,DF12,DF29,DF31,DF34,"
        "DF3A,DF45,DF46,DF49,DF4A,DF4E,DF4F,DF51-DF56,DF58-DF5C,DF64,DF65,DF6D-DF6F,DF75-DFFF",
    ),
    (
        "D805",
        "DC4B-DC4F,DC5A-DC5D,DC62-DC7F,DCC6,DCC8-DCCF,DCDA-DD7F,DDB6,DDB7,DDC1-DDD7,"
        "DDDE-DDFF,DE41-DE43,DE45-DE4F,DE5A-DE7F,DEB9-DEBF,DECA-DEFF,DF1B,DF1C,DF2C-DF2F,"
        "DF3A-DFFF",
    ),
    (
        "D806",
        "DC3B-DC9F,DCEA-DCFE,DD07,DD08,DD0A,DD0B,DD14,DD17,DD36,DD39,DD3A,DD44-DD4F,"
        "DD5A-DD9F,DDA8,DDA9,DDD8,DDD9,DDE2,DDE5-DDFF,DE3F-DE46,DE48-DE4F,DE9A-DE9C,"
        "DE9E-DEBF,DEF9-DFFF",
    ),
    (
        "D807",
        "DC09,DC37,DC41-DC4F,DC5A-DC71,DC90,DC91,DCA8,DCB7-DCFF,DD07,DD0A,DD37-DD39,DD3B,"
        "DD3E,DD48-DD4F,DD5A-DD5F,DD66,DD69,DD8F,DD92,DD99-DD9F,DDAA-DEDF,DEF7-DFAF,DFB1-DFFF",
    ),
    ("D808", "DF9A-DFFF"),
    ("D809", "DC6F-DC7F,DD44-DFFF"),
    (
        "D80A,D80B,D80E-D810,D812-D819,D824-D82B,D82D,D82E,D830-D833,D837,D839,D83D,D83F,D87B-D87D,D87F,D885-DB3F,DB41-DBFF",
        "DC00-DFFF",
    ),
    ("D80D", "DC2F-DFFF"),
    ("D811", "DE47-DFFF"),
    (
        "D81A",
        "DE39-DE3F,DE5F,DE6A-DECF,DEEE,DEEF,DEF5-DEFF,DF37-DF3F,DF44-DF4F,DF5A-DF62,"
        "DF78-DF7C,DF90-DFFF",
    ),
    ("D81B", "DC00-DE3F,DE80-DEFF,DF4B-DF4E,DF88-DF8E,DFA0-DFDF,DFE2,DFE5-DFEF,DFF2-DFFF"),
    ("D821", "DFF8-DFFF"),
    ("D823", "DCD6-DCFF,DD09-DFFF"),
    ("D82C", "DD1F-DD4F,DD53-DD63,DD68-DD6F,DEFC-DFFF"),
    ("D82F", "DC6B-DC6F,DC7D-DC7F,DC89-DC8F,DC9A-DC9C,DC9F-DFFF"),
    ("D834", "DC00-DD64,DD6A-DD6C,DD73-DD7A,DD83,DD84,DD8C-DDA9,DDAE-DE41,DE45-DFFF"),
    (
        "D835",
        "DC55,DC9D,DCA0,DCA1,DCA3,DCA4,DCA7,DCA8,DCAD,DCBA,DCBC,DCC4,DD06,DD0B,DD0C,DD15,"
        "DD1D,DD3A,DD3F,DD45,DD47-DD49,DD51,DEA6,DEA7,DEC1,DEDB,DEFB,DF15,DF35,DF4F,DF6F,"
        "DF89,DFA9,DFC3,DFCC,DFCD",
    ),
    ("D836", "DC00-DDFF,DE37-DE3A,DE6D-DE74,DE76-DE83,DE85-DE9A,DEA0,DEB0-DFFF"),
    (
        "D838",
        "DC07,DC19,DC1A,DC22,DC25,DC2B-DCFF,DD2D-DD2F,DD3E,DD3F,DD4A-DD4D,DD4F-DEBF,DEFA-DFFF",
    ),
    ("D83A", "DCC5-DCCF,DCD7-DCFF,DD4C-DD4F,DD5A-DFFF"),
    (
        "D83B",
        "DC00-DDFF,DE04,DE20,DE23,DE25,DE26,DE28,DE33,DE38,DE3A,DE3C-DE41,DE43-DE46,DE48,"
        "DE4A,DE4C,DE50,DE53,DE55,DE56,DE58,DE5A,DE5C,DE5E,DE60,DE63,DE65,DE66,DE6B,DE73,"
        "DE78,DE7D,DE7F,DE8A,DE9C-DEA0,DEA4,DEAA,DEBC-DFFF",
    ),
    ("D83C", "DC00-DD2F,DD4A-DD4F,DD6A-DD6F,DD8A-DFFF"),
    ("D83E", "DC00-DFEF,DFFA-DFFF"),
    ("D869", "DEDE-DEFF"),
    ("D86D", "DF35-DF3F"),
    ("D86E", "DC1E,DC1F"),
    ("D873", "DEA2-DEAF"),
    ("D87A", "DFE1-DFFF"),
    ("D87E", "DE1E-DFFF"),
    ("D884", "DF4B-DFFF"),
    ("DB40", "DC00-DCFF,DDF0-DFFF"),
)


def _parse_hex_ranges(spec: str) -> tuple[tuple[int, int], ...]:
    ranges: list[tuple[int, int]] = []
    for part in spec.split(","):
        if "-" in part:
            lo, hi = part.split("-", 1)
            ranges.append((int(lo, 16), int(hi, 16)))
        else:
            val = int(part, 16)
            ranges.append((val, val))
    return tuple(ranges)


def _build_single_table() -> bytearray:
    table = bytearray(0x10000)
    for lo, hi in _parse_hex_ranges(_SLUG_SINGLE_HEX):
        table[lo:hi + 1] = b"\x01" * (hi - lo + 1)
    return table


_SLUG_SINGLE_TABLE = _build_single_table()
_SLUG_MULTI_TABLES = tuple(
    (_parse_hex_ranges(hi_spec), _parse_hex_ranges(lo_spec))
    for hi_spec, lo_spec in _SLUG_MULTI_HEX
)


def _in_ranges(code: int, ranges: tuple[tuple[int, int], ...]) -> bool:
    for lo, hi in ranges:
        if lo <= code <= hi:
            return True
    return False


def _multi_low_matcher(code: int) -> tuple[tuple[int, int], ...] | None:
    for hi_ranges, lo_ranges in _SLUG_MULTI_TABLES:
        if _in_ranges(code, hi_ranges):
            return lo_ranges
    return None


def _compat_slug(value: str, maintain_case: bool = False) -> str:
    if type(value) is not str:
        return ""
    if not maintain_case:
        value = value.lower()
    raw = value.encode("utf-16-le")
    pos = 0
    total = len(raw)
    out = bytearray()
    while pos < total:
        unit = raw[pos] | (raw[pos + 1] << 8)
        pos += 2
        if unit == 0x0020:
            out.append(0x2D)
            out.append(0x00)
            continue
        if _SLUG_SINGLE_TABLE[unit]:
            continue
        lo_ranges = _multi_low_matcher(unit)
        if lo_ranges is not None:
            if pos == total:
                break
            nxt = raw[pos] | (raw[pos + 1] << 8)
            if _in_ranges(nxt, lo_ranges):
                pos += 2
                continue
        out.append(unit & 0xFF)
        out.append(unit >> 8)
    return bytes(out).decode("utf-16-le")


class CompatGithubSlugger:
    """Surrogate-free Python 3.11-3.13+ drop-in equivalent of github-slugger==0.0.3."""

    def __init__(self):
        self.reset()

    def reset(self):
        self.occurrences: dict[str, int] = {}

    def slug(self, value: str, maintain_case: bool = False) -> str:
        result = _compat_slug(value, maintain_case)
        original_slug = result
        count = self.occurrences.get(original_slug, 0)
        while self.occurrences.get(result, None) is not None:
            count += 1
            result = f"{original_slug}-{count}"
        self.occurrences[original_slug] = count
        self.occurrences[result] = 0
        return result


GithubSlugger = _ExternalGithubSlugger or CompatGithubSlugger

# Golden anchor vectors captured from github-slugger==0.0.3 on Python 3.12.
_SLUGGER_GOLDEN_VECTORS = (
    ("安装与使用", "安装与使用"),
    ("原生 Mod 开发", "原生-mod-开发"),
    ("五组 120 天实测", "五组-120-天实测"),
    ("已有第三方 version.dll 时使用插件入口", "已有第三方-versiondll-时使用插件入口"),
    ("v0.5.7 - 2027-01-01", "v057---2027-01-01"),
    ("v0.5.3 — 2026-12-30", "v053--2026-12-30"),
    ("16 GB 机器内存不足、存档峰值或 CPU 占用偏高", "16-gb-机器内存不足存档峰值或-cpu-占用偏高"),
    ("6. 下一期：仅更改安装根目录名", "6-下一期仅更改安装根目录名"),
    ("Optional plugin entry for an existing third-party version.dll",
     "optional-plugin-entry-for-an-existing-third-party-versiondll"),
    ("v0.5.0 Single-player and multiplayer benchmarks",
     "v050-single-player-and-multiplayer-benchmarks"),
    ("Rocket 🚀 Launch & C++20/Win64 (v2.0)", "rocket--launch--c20win64-v20"),
    ("𠀀 CJK Ext-B", "𠀀-cjk-ext-b"),
)


def verify_slugger():
    """Verify CompatGithubSlugger matches github-slugger==0.0.3 golden vectors and dedup rules."""
    compat = CompatGithubSlugger()
    external = _ExternalGithubSlugger() if _ExternalGithubSlugger is not None else None
    for heading, expected in _SLUGGER_GOLDEN_VECTORS:
        got = compat.slug(heading)
        if got != expected:
            raise AssertionError(f"Slug mismatch for {heading!r}: expected {expected!r}, got {got!r}")
        if external is not None:
            ext_got = external.slug(heading)
            if ext_got != got:
                raise AssertionError(
                    f"CompatGithubSlugger diverged from github-slugger for {heading!r}: {got!r} != {ext_got!r}"
                )
    dedup = CompatGithubSlugger()
    seq = [dedup.slug(h) for h in ("Section", "Section", "Section 1", "Section")]
    if seq != ["section", "section-1", "section-1-1", "section-2"]:
        raise AssertionError(f"Unexpected duplicate slug sequence: {seq!r}")
    if external is not None:
        ext_dedup = _ExternalGithubSlugger()
        ext_seq = [ext_dedup.slug(h) for h in ("Section", "Section", "Section 1", "Section")]
        if ext_seq != seq:
            raise AssertionError(f"Dedup sequence mismatch vs github-slugger: {seq!r} != {ext_seq!r}")
    if CompatGithubSlugger().slug("KeepCase_OK", maintain_case=True) != "KeepCase_OK":
        raise AssertionError("maintain_case=True regression")


def read(name):
    return (ROOT / name).read_text(encoding="utf-8")


def check_links():
    if MarkdownIt is None:
        raise ModuleNotFoundError("markdown_it is required for check_links(); install scripts/docs-requirements.txt")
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
    verify_slugger()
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
