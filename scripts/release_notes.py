"""Build GitHub release notes from the matching Chinese changelog entry."""
import argparse
import re
from pathlib import Path
from urllib.parse import urljoin

ROOT = Path(__file__).resolve().parents[1]


def render(tag, archive, repo):
    if not re.fullmatch(r"v\d+\.\d+\.\d+(?:-[\w.-]+)?", tag):
        raise ValueError(f"Unexpected release tag: {tag}")
    log = (ROOT / "docs/CHANGELOG.md").read_text(encoding="utf-8")
    entries = re.split(r"(?m)^## ", log)
    matches = [e for e in entries if e.startswith(f"[{tag}] ")]
    if len(matches) != 1:
        raise ValueError(f"Expected exactly one CHANGELOG entry for {tag}")
    body = matches[0].partition("\n")[2].split("\n[v", 1)[0].strip()
    if not body:
        raise ValueError(f"Empty release notes for {tag}")
    base = f"https://github.com/{repo}/blob/{tag}"
    body = re.sub(r"\]\((?!https?://|#)([^)\s]+)\)",
                  lambda m: f"]({urljoin(base + '/docs/', m[1])})", body)
    return f"""[中文安装指南]({base}/README.md#安装与使用) · [English installation guide]({base}/README.en.md#installation)

先关闭游戏和启动器。用同一版本的 `SHA256SUMS.txt` 核对 `{archive}`，解压到游戏目录外，再将 `version.dll` 和整个 `V3Performance/` 复制到 `binaries/`。若 `binaries/` 中已有第三方 `version.dll`，请先参阅上方安装指南（可改名为 `version_orig.dll`，或在 `V3Performance/chain_dll.txt` 中写入自定义单行 `.dll` 文件名），切勿直接覆盖。保持 Steam 运行并打开 `V3Performance/Play.exe`。包内自带 `V3Performance/设置Steam一键启动.cmd`，可一键配置或还原 Steam 启动项；`Play.exe` 启动后默认在后台静默检查更新，并在游戏退出后原子替换 DLL（可在 `--` 前加 `--no-update` 或在 `V3Performance/update_config.txt` 写入 `auto_update=off` 关闭；多人联机请保持全员版本一致）。

Close the game and launcher. Verify `{archive}` against `SHA256SUMS.txt`, extract outside the game folder, then copy `version.dll` and the entire `V3Performance/` folder into `binaries/`. If `binaries/` already contains a third-party `version.dll`, consult the guide above first (rename it to `version_orig.dll` or specify a single-line `.dll` filename in `V3Performance/chain_dll.txt`) instead of overwriting it. Run `V3Performance/Play.exe` with Steam open. The archive includes `V3Performance/Setup_Steam_Launch.cmd` (and `V3Performance/设置Steam一键启动.cmd`) to configure or restore the Steam launch option in one click. By default `Play.exe` silently checks for updates in the background and atomically replaces DLLs after the game exits (opt out with `--no-update` before `--`, or `auto_update=off` in `V3Performance/update_config.txt`; keep all multiplayer players on the same version).

## {tag}

{body}

[测试结果]({base}/docs/RESULTS.md) · [Benchmarks and limitations]({base}/docs/en/RESULTS.md) · [Troubleshooting]({base}/docs/en/TROUBLESHOOTING.md)
"""


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tag")
    parser.add_argument("archive")
    parser.add_argument("repo")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_text(render(args.tag, args.archive, args.repo), encoding="utf-8")
