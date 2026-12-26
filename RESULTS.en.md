# Benchmark results and limitations

[简体中文](RESULTS.md) | **English** · [Home](README.en.md) · [Reproduction guide](docs/en/BENCHMARKING.md)

## Five 120-day scenarios

The [v0.4.1 summary](README.en.md#benchmarks) compares Speed 5 on the same Windows x64 machine using DX11. All five scenarios passed the simulation comparison. Two also passed the stricter normalized save-state comparison. These checks cover the measured intervals. Save compatibility requires a separate load, save and reload test.

The [shared measurements](RESULTS.md#v041-五组实测) list scenario, elapsed seconds, seconds per day and days per second, normal-day average, weekly average and peak, CPU cycles and validation. Values run from baseline to patched. A smaller time and a higher days-per-second rate both indicate faster simulation.

See [benchmark saves](docs/save/README.md) for available inputs. Raw local archives are not distributed. The public CLI currently measures 60 days for Victorian Century and has no Cold War Project option. See [inputs and limits](docs/en/BENCHMARKING.md).

## Long-run stability and known differences

The unmodded v0.4.1 campaign ran from February 1836 to January 1936 without crashing. Elapsed time fell from 158.22 to 101.65 minutes. Annual error counts matched in 95 of 100 years. A small divergence appeared late in the campaign. The cause is unknown, so the run cannot establish identical simulation over a century.

Victorian Century completed the patched run without a crash. No matching baseline is recorded, so no speedup is reported. See the [shared long-run table](RESULTS.md#百年稳定性测试与已知差异).

## Archive

The [historical index](RESULTS.md#历史测试索引) includes earlier versions, isolated experiments and discarded approaches. Check the mod set, autosave schedule and time window before comparing versions. [Cross-CPU measurements](RESULTS.md#跨-cpu-验证) and [offline kernel results](RESULTS.md#离线部分和证据) are separate from in-game speedups.
