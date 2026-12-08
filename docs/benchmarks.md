# Benchmarks

Core uses [Google Benchmark](https://github.com/google/benchmark) (Apache-2.0) to measure the speed of hot paths. Use the benchmarks to find slow code before you optimise it, and to make sure that a change does not make code slower.

## Rules

1. Each library with real-time or bulk-data code has benchmarks in `libs/<name>/bench/*_bench.cpp`.
2. New hot-path code comes with a benchmark in the same pull request. Hot paths are the audio thread, DSP, decoding and encoding, analysis and database queries.
3. Give the throughput with `SetItemsProcessed` (frames) or `SetBytesProcessed` (bytes), so that results compare across block sizes.
4. Put a `///` summary above each benchmark function. `BENCHMARK(...)` lines do not need one.
5. Make sure that the benchmark measures the real work:
   - Do not let a buffer decay to denormals. Copy fresh input for each run, or use `dc::dsp::DenormalGuard` as the audio thread does.
   - A `Player` benchmark must keep the buffer full. The `underruns` counter must be 0.

## Build and run

`DC_BUILD_BENCHMARKS=ON` adds the executable `dc_<name>_bench` for each library. All presets set it ON, so CI compiles the benchmarks on every platform. Measure only with a Release build:

```sh
cmake --preset linux-bench
cmake --build --preset linux-bench
build/linux-bench/libs/dsp/dc_dsp_bench
```

Useful options:

| Option | Effect |
| --- | --- |
| `--benchmark_filter=<regex>` | Runs only the benchmarks with a matching name |
| `--benchmark_repetitions=5` | Runs each benchmark 5 times and gives the mean, median and spread |
| `--benchmark_out=<file> --benchmark_out_format=json` | Writes the results to a JSON file |

## Compare two results

`tools/compare_benchmarks.py BASE_DIR NEW_DIR` compares two folders of JSON results and writes a Markdown table. A benchmark that is more than 15% slower (`--threshold`) gets a warning.

For optimisation work, use a quiet computer: close other programs and connect the power supply. Run with `--benchmark_repetitions=10` before and after the change. Use a profiler (perf, Instruments, VTune or Superluminal) to find the hotspot before you change code.

## CI

The `benchmarks` job runs all benchmarks in a Release build on Linux, 3 times each:

- A push to `main` saves the results as the baseline.
- A pull request compares its results with the last baseline. The table is in the job summary. The results are also an artifact of the run.
- A slowdown of more than 15% gives a warning. It does not fail the job, because shared CI computers are noisy. A reviewer decides if the slowdown is real.
