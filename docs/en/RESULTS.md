# Benchmark results and limitations

[简体中文](../RESULTS.md) | **English** · [Home](../../README.en.md) · [Reproduction guide](BENCHMARKING.md)

## v0.5.0 Single-player and multiplayer highlights

`v0.5.0` supports **both single-player and multiplayer** on Steam Victoria 3 `1.15.3` (Windows x64). See the full [Chinese `v0.5.0` section](../RESULTS.md#v050-联机与单机实测) for per-phase breakdowns.

- **Single-player [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 1878 60-day (with Wave 3):** `156.53 → 51.17 s` (**`3.06×`**, `1.173 d/s`, `7.4%` faster than `v0.4.2` `55.26 s`); `11,158/11,158` zero-diff shadow checks and byte-identical 265 MB saves.
- **Multiplayer [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) 1878 20-minute heterogeneous test:**
  - **Laptop client (14C/20T):** `0.253 → 0.7205 d/s` (**`2.85×`** vs baseline, **`+53.6% / 1.54×`** vs `v0.4.4` `0.469 d/s`) over `951.75` days (`2.6` yr); 3-day checksum `check6` **`589.4 → 136.4 ms` (`4.32×`)**.
  - **Desktop host (8C/16T):** `0.579 → 1.1328 d/s` (**`1.96×`** vs baseline, **`+40.2% / 1.40×`** vs `v0.4.4` `0.808 d/s`) over `1,452.50` days (nearly `4` yr); `check6` **`223.6 → 67.8 ms` (`3.30×`)**; `oos=0` through `1500.5 s` before logging `oos=1/1534.8s` after the client's late `tick=3324` divergence.
  - **Sync:** `infra_sync_fix` eliminates the vanilla `1.15.3` `0xdde080` race causing `4:Counters` (`travel_connection`) desyncs and extends the client zero-desync streak **`3.2×`** (`1,038 → 3,323/3,323` ticks, `831` days / `19.4` min); a separate late `[0:RANDOM_COUNT]` divergence appeared at `tick=3324` (`1881.1.10`, `21.6` min) and remains under investigation.

## Five 120-day scenarios

The [five-scenario summary](../../README.en.md#benchmarks) compares Speed 5 on the same Windows x64 machine using DX11 (**`1.43×–2.80×`**, **`-23%–46%`** CPU cycles). The 1894 and 1902 saves use [Naval Treaty Expanded](https://steamcommunity.com/sharedfiles/filedetails/?id=3838936983) and [Iron & Steam: Naval Overhaul](https://steamcommunity.com/sharedfiles/filedetails/?id=3726415174). The 1920 save uses [Industry & Wealth](https://steamcommunity.com/sharedfiles/filedetails/?id=3860404737). Rows `1894`, `1902`, and `1920` are now updated to **`v0.5.0`** against the unchanged unpatched baselines (`1.55×`, `1.58×`, `1.43×`; `2.4%–5.3%` faster than `v0.4.1`), while `1878` (`2.24×`) and `2009` (`2.80×`) keep their original same-baseline **`v0.4.1`** pairs pending same-branch/same-version retests (Steam online login added `player_manager` slot `14={ country=95 }` on `1878`; Workshop `2941771030` auto-updated from `v0.3.1` to `v0.3.3` on `2009`). All five pairs passed simulation checks, and `1894` / `2009` also passed normalized save-state checks.

The [shared measurements](../RESULTS.md#五组-120-天实测) list scenario, elapsed seconds, seconds per day and days per second, normal-day average, weekly average and peak, CPU cycles, validation, historical `v0.4.1` numbers for the first three scenarios, and standalone `v0.5.0` observations for `1878` (`100.428 s`, byte-identical to same-day unpatched `1878.11.1`) and `2009` (`v0.3.3`, `59.777 s`). A smaller time and a higher days-per-second rate both indicate faster simulation.

See [benchmark saves](../save/README.md) for available inputs. Raw local archives are not distributed. The public CLI currently measures 60 days for [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) and has no [Cold War Project](https://steamcommunity.com/sharedfiles/filedetails/?id=2941771030) option. See [inputs and limits](BENCHMARKING.md).

## Long-run stability and known differences

Both full-century campaigns ran from the same neutral observer seed per campaign (`1836.2.1 → 1936.1.1`, `36,469` game days) under v0.4.1 with yearly autosaves (older autosaves pruned on a rolling basis). All four runs (400 simulated years total) exited cleanly (`exit=0`) with zero crashes.

Both campaigns diverged late in the century (`same_sim=FALSE` at `1936.1.1`) for reasons not yet identified: annual error counts matched in `95/100` years on unmodded `1.15.3` (diverging in `1925` and `1933–1935`) and in `59/100` years on *[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272)* (locked across `1836–1865` and `1876–1903`, diverging from `1904` onward). Short 120-day hash matches therefore do not establish identical simulation over a century.

| Century campaign | Unpatched `base` | `V3Performance v0.4.1` | Comparison and notes |
|---|---|---|---|
| **Unmodded 1.15.3 (no mods)** | `9,493.33 s` (`158.22 min`, `3.842 d/s`, normal `0.211 s/d`, weekly avg `0.553 s` / peak `1.805 s`, `171,208.8 Gcyc`, peak private `17.84 GiB`) | **`6,099.00 s`** (`101.65 min`, `5.980 d/s`, normal `0.130 s/d`, weekly avg `0.389 s` / peak `1.499 s`, `129,824.4 Gcyc`, peak private `17.44 GiB`) | **`1.557×`** (**`-56.57 min`** saved, **`-24.2%`** CPU cycles, `-0.40 GiB` peak private; steady `1.53×–1.57×` across all 10 decades; `95/100` years matching annual error counts, `same_sim=FALSE` at year 100, final save `218.61 / 218.96 MB`, `0/0` missing functions, `21/21` assertions). |
| **[Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) (VC)** | `20,185.73 s` (`336.43 min`, `1.81 d/s`, normal `0.428 s/d`, weekly avg `1.306 s` / peak `3.902 s`, `344,284.0 Gcyc`, peak private `20.11 GiB`) | **`11,444.88 s`** (`190.75 min`, `3.19 d/s`, normal `0.230 s/d`, weekly avg `0.813 s` / peak `2.874 s`, `232,001.5 Gcyc`, peak private `20.18 GiB`) | **`1.764×`** (**`-145.7 min`** / `2h 26m` saved, **`-32.6%`** CPU cycles, `+0.07 GiB` peak private; `1.57×–1.92×` across all 10 decades; `59/100` years matching annual error counts, divergence from `1904`, `same_sim=FALSE` at year 100, final save `345.10 / 344.75 MB`, `2/2` missing functions, `22/23` assertions). |

<details>
<summary><b>1836–1936 decade-by-decade breakdown (Unmodded 1.15.3 and Victorian Century)</b></summary>

#### Unmodded 1.15.3 (`base → v0.4.1`)

| Decade (days) | Elapsed (s) | Speedup | Days/s | Normal day avg. (s/d) | Weekly avg. (s) | Weekly peak (s) | `Gcyc` (`% Δ`) | Peak private (GiB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `1836–1846` (`3,619`) | `617.9 → 394.6` | **1.57×** | `5.86 → 9.17` | `0.148 → 0.089` | `0.299 → 0.221` | `0.835 → 0.736` | `9,782 → 7,688` (`-21.4%`) | `15.41 → 15.39` |
| `1846–1856` (`3,650`) | `713.5 → 464.3` | **1.54×** | `5.12 → 7.86` | `0.168 → 0.105` | `0.358 → 0.261` | `0.968 → 0.852` | `11,948 → 9,311` (`-22.1%`) | `15.72 → 15.45` |
| `1856–1866` (`3,650`) | `804.6 → 512.7` | **1.57×** | `4.54 → 7.12` | `0.188 → 0.115` | `0.413 → 0.292` | `0.936 → 0.803` | `13,504 → 10,208` (`-24.4%`) | `15.84 → 15.71` |
| `1866–1876` (`3,650`) | `784.2 → 500.1` | **1.57×** | `4.66 → 7.30` | `0.180 → 0.110` | `0.425 → 0.302` | `0.998 → 0.870` | `13,537 → 10,379` (`-23.3%`) | `16.05 → 15.77` |
| `1876–1886` (`3,650`) | `867.6 → 554.2` | **1.57×** | `4.21 → 6.59` | `0.197 → 0.120` | `0.481 → 0.340` | `1.182 → 0.979` | `15,023 → 11,550` (`-23.1%`) | `16.32 → 16.17` |
| `1886–1896` (`3,650`) | `912.3 → 583.3` | **1.56×** | `4.00 → 6.26` | `0.203 → 0.124` | `0.535 → 0.373` | `1.223 → 1.024` | `16,616 → 12,692` (`-23.6%`) | `16.63 → 16.22` |
| `1896–1906` (`3,650`) | `980.7 → 640.1` | **1.53×** | `3.72 → 5.70` | `0.214 → 0.134` | `0.594 → 0.425` | `1.347 → 1.143` | `18,012 → 13,941` (`-22.6%`) | `16.82 → 16.47` |
| `1906–1916` (`3,650`) | `1,136.0 → 735.3` | **1.55×** | `3.21 → 4.96` | `0.245 → 0.152` | `0.711 → 0.497` | `1.480 → 1.195` | `21,252 → 16,106` (`-24.2%`) | `17.84 → 17.44` |
| `1916–1926` (`3,650`) | `1,280.2 → 814.2` | **1.57×** | `2.85 → 4.48` | `0.272 → 0.166` | `0.825 → 0.564` | `1.756 → 1.494` | `24,142 → 17,880` (`-25.9%`) | `17.23 → 16.93` |
| `1926–1936` (`3,650`) | `1,396.3 → 900.1` | **1.55×** | `2.61 → 4.06` | `0.298 → 0.185` | `0.892 → 0.619` | `1.805 → 1.499` | `27,393 → 20,069` (`-26.7%`) | `17.65 → 17.06` |

#### [Victorian Century](https://steamcommunity.com/sharedfiles/filedetails/?id=3219394272) (`base → v0.4.1`)

| Decade (days) | Elapsed (s) | Speedup | Days/s | Normal day avg. (s/d) | Weekly avg. (s) | Weekly peak (s) | `Gcyc` (`% Δ`) | Peak private (GiB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `1836–1846` (`3,619`) | `851.7 → 542.5` | **1.57×** | `4.25 → 6.67` | `0.201 → 0.123` | `0.430 → 0.306` | `1.187 → 1.003` | `13,836 → 10,532` (`-23.9%`) | `16.43 → 16.21` |
| `1846–1856` (`3,650`) | `1,064.0 → 667.6` | **1.59×** | `3.43 → 5.47` | `0.246 → 0.146` | `0.565 → 0.401` | `1.367 → 1.167` | `17,825 → 13,236` (`-25.7%`) | `16.75 → 16.63` |
| `1856–1866` (`3,650`) | `1,225.1 → 731.2` | **1.68×** | `2.98 → 4.99` | `0.271 → 0.152` | `0.722 → 0.490` | `1.524 → 1.201` | `20,728 → 14,778` (`-28.7%`) | `17.14 → 16.85` |
| `1866–1876` (`3,650`) | `1,602.8 → 922.8` | **1.74×** | `2.28 → 3.96` | `0.341 → 0.187` | `1.028 → 0.648` | `1.743 → 1.407` | `27,400 → 18,717` (`-31.7%`) | `17.75 → 17.36` |
| `1876–1886` (`3,650`) | `2,322.2 → 1,206.9` | **1.92×** | `1.57 → 3.02` | `0.481 → 0.239` | `1.565 → 0.878` | `3.530 → 2.135` | `38,382 → 23,770` (`-38.1%`) | `18.46 → 17.80` |
| `1886–1896` (`3,650`) | `2,327.7 → 1,303.2` | **1.79×** | `1.57 → 2.80` | `0.480 → 0.258` | `1.587 → 0.955` | `3.902 → 2.129` | `40,591 → 26,264` (`-35.3%`) | `18.88 → 18.24` |
| `1896–1906` (`3,650`) | `2,610.1 → 1,425.0` | **1.83×** | `1.40 → 2.56` | `0.540 → 0.284` | `1.765 → 1.027` | `3.202 → 2.368` | `44,291 → 28,691` (`-35.2%`) | `19.11 → 18.53` |
| `1906–1916` (`3,650`) | `2,749.8 → 1,498.1` | **1.84×** | `1.33 → 2.44` | `0.574 → 0.296` | `1.829 → 1.096` | `3.182 → 2.874` | `46,302 → 30,181` (`-34.8%`) | `19.69 → 19.17` |
| `1916–1926` (`3,650`) | `2,563.6 → 1,605.1` | **1.60×** | `1.42 → 2.27` | `0.528 → 0.319` | `1.747 → 1.162` | `3.602 → 2.648` | `44,701 → 32,769` (`-26.7%`) | `20.02 → 19.45` |
| `1926–1936` (`3,650`) | `2,868.7 → 1,542.2` | **1.86×** | `1.27 → 2.37` | `0.613 → 0.298` | `1.823 → 1.171` | `3.370 → 2.480` | `50,230 → 33,064` (`-34.2%`) | `20.11 → 20.18` |

</details>

See also the [Chinese long-run table](../RESULTS.md#百年稳定性测试与已知差异).

## Archive

The [historical index](../RESULTS.md#历史测试索引) includes earlier versions, isolated experiments and discarded approaches. Check the mod set, autosave schedule and time window before comparing versions. [Cross-CPU measurements](../RESULTS.md#跨-cpu-验证) and [offline kernel results](../RESULTS.md#离线部分和证据) are separate from in-game speedups.
