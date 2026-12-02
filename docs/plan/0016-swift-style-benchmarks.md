# 0016: Swift-style benchmark runner and reporting

- Status: in progress (updated 2026-12-02)
- Decisions: decision 0040 (not written yet) to settle the nanosecond clock
  contract, the `Benchmark` module surface, and the `stdout` wire format.
  Builds on [0020](../decisions/0020-function-values.md) (function values) and
  [0029](../decisions/0029-contracts-and-owned-host-resources.md) (host queries
  and clocks).
- Spec: [§18.8](../../specs/18-host.md#188-clocks) (clocks)

## Goal

Adopt the split-responsibility architecture used by Swift's compiler benchmark
suite (`swift/benchmark`: in-process Swift timing printing structured lines to
`stdout`, orchestrated by Python `Benchmark_Driver` and `compare_perf_tests.py`)
while keeping Joyeer's existing strengths (independent checksum verification and
interleaved A/B paired bootstrap 95% confidence intervals).

```text
[benchmark/Benchmark/]       <-- Pure-Joyeer standard module (staged to <toolchain>/lib/Benchmark)
  - BenchmarkCase (name, optional setUp/tearDown, run, optional expectedChecksum)
  - Automatic warmup + iteration calibration + in-process nanosecond clock + percentiles
  - Emits one structured machine-readable line per case to stdout (JSONL or CSV)
        |
        v  Compiled into per-suite Joyeer benchmark executables (-O0 / -O2)
[benchmark/workloads/]       <-- Migrated array, dict, string, concurrency, equality workloads
        |
        v  stdout pipe
[benchmark/driver.py]        <-- Unified Python 3.9+ driver replacing the 6 ad-hoc scripts
  - build   : Compile baseline/candidate binaries (-O0/-O2), record executable_bytes in manifest.json
  - run     : Run isolated subprocesses or interleaved A/B pairs, verify checksums, write report.json
  - compare : Compute paired median ratios + deterministic Bootstrap 95% CI
  - report  : Render terminal tables or Swift-style Markdown grouped by Regressions / Improvements / Within Noise
```

Under this design, Joyeer benchmark executables measure only the hot loop
in-process (eliminating Windows ~90 ms process-startup dilution) with zero
compiler changes required in v1, while Python remains the single orchestration,
storage, statistical-comparison, and reporting tool.

[runtime_benchmark.cpp](../../benchmark/runtime/runtime_benchmark.cpp) (C ABI
and raw allocator microbenchmarks) and
[indirect-benchmark.c](../../benchmark/c-interop/indirect-benchmark.c) (C
function-pointer comparison) stay as lower-level complementary harnesses.

## Definition of done

- `System.monotonicNanoseconds(): Result<Int, HostQueryError>` is specified in
  [§18.8](../../specs/18-host.md#188-clocks) and implemented on Windows, Linux,
  and macOS without heap allocation per reading, with overflow-safe conversion
  and passing cross-platform CTests.
- A pure-Joyeer `Benchmark` standard module lives at `benchmark/Benchmark/`, is
  staged by CMake into `<toolchain>/lib/Benchmark` alongside the standard
  modules from `lib/`, and has pass/fail unit tests under `tests/benchmark/`
  registered with CTest.
- Benchmark executables built against `Benchmark` support `--list`,
  `--filter <name>`, `--warmup <n>`, `--samples <n>`, `--min-sample-ms <ms>`,
  `--smoke`, and `--format jsonl|csv`, calibrate iteration counts automatically,
  verify optional expected checksums, and emit structured per-case timing
  records (including `min`, `median`, `p90`, `p99`, and `checksum`) to `stdout`.
- `benchmark/driver.py` (Python 3.9+ standard library only, `subprocess.run`
  with argument arrays) provides `build`, `run`, `compare`, and `report`
  subcommands:
  - `build` compiles `-O0` and `-O2` binaries into a fresh output directory and
    writes a `manifest.json` with compiler, commit, host metadata, and
    `executable_bytes`.
  - `run` executes cases in isolated subprocesses or interleaved A/B pairs,
    parses `stdout` records, checks checksums, and writes a versioned
    `report.json`.
  - `compare` / `report` compute paired median ratios and deterministic
    Bootstrap 95% confidence intervals and render `text`, `markdown` (grouped
    into **Regressions**, **Improvements**, and **Within Noise & Unchanged**
    with noise markers), and `json` outputs.
- Existing workload suites under `benchmark/workloads/` (`arrays`, `dicts`,
  `strings`, `concurrency`, `equality`) are migrated incrementally onto
  `Benchmark` + `benchmark/driver.py` with their checksums preserved and verified
  against the previous scripts on one machine, and the redundant per-workload
  Python scripts are retired.
- [benchmark/README.md](../../benchmark/README.md) documents the unified CLI,
  record schema, and report workflow.
- [runtime_benchmark.cpp](../../benchmark/runtime/runtime_benchmark.cpp) and
  [indirect-benchmark.c](../../benchmark/c-interop/indirect-benchmark.c) remain
  working as lower-level C ABI / C-interop microbenchmarks.

## Current state

- **Phases 1–4 are implemented and verified on Windows ARM64** (with Windows,
  Linux, and macOS IR/frontend checking for `System.monotonicNanoseconds()`).
  - `System.monotonicNanoseconds()` is implemented in
    [queries.joyeer](../../lib/System/queries.joyeer),
    [queries_windows.joyeer](../../lib/System/queries_windows.joyeer), and
    [queries_posix.joyeer](../../lib/System/queries_posix.joyeer) using
    stack-allocated slots (`joyeer_intrinsic_stack_slot`) with zero Joyeer
    runtime heap allocations.
  - The pure-Joyeer `Benchmark` standard module lives at
    [benchmark/Benchmark/](../../benchmark/Benchmark/project.toml), is staged
    into `<toolchain>/lib/Benchmark` by CMake, and is covered by
    `BenchmarkModule.*` CTests under [tests/benchmark/](../../tests/benchmark/CMakeLists.txt).
  - [benchmark/driver.py](../../benchmark/driver.py) unifies `build`, `run`,
    `compare`, and `report` with paired Bootstrap 95% CI and Swift-style
    grouped Markdown reports, covered by `BenchmarkDriverTests`.
  - All five workload suites (`suite_arrays.joyeer`, `suite_dicts.joyeer`,
    `suite_strings.joyeer`, `suite_concurrency.joyeer`, `suite_equality.joyeer`)
    are migrated and the five redundant per-workload Python scripts are retired;
    [benchmark_addressor.py](../../benchmark/workloads/benchmark_addressor.py)
    now uses [driver.py](../../benchmark/driver.py) directly.
- **Remaining:** native Linux and macOS runtime execution of
  `monotonicNanoseconds()` and the migrated suites, decision 0040 write-up if
  desired, and optional Phase 5 follow-ups.

## Todo

Everything benchmark-related stays under [benchmark/](../../benchmark/README.md)
(including the `Benchmark` standard module at `benchmark/Benchmark/`, staged by
CMake into `<toolchain>/lib/Benchmark`), and no benchmark target is registered
with CTest. Only pass/fail unit tests of the clock, `Benchmark` library logic,
and Python driver belong under `tests/`.

### Phase 1: Monotonic nanosecond clock in `System`

- [x] Amend [§18.8](../../specs/18-host.md#188-clocks) for
  `monotonicNanoseconds(): Result<Int, HostQueryError>` (specifying overflow
  and zero-allocation guarantees) and review with `language-designer`.
  Evidence: updated `specs/18-host.md` §18.8 incorporating `language-designer`
  findings (nonnegative floor-rounded readings, concurrent safety, no Joyeer
  heap allocation, fallback `QueryFailed` code, platform details moved to
  implementation note).
- [x] Write failing cross-platform tests in `tests/` verifying monotonicity,
  plausible elapsed duration across a short wait, overflow-safe tick/timespec
  conversion edge cases, and zero runtime heap allocation across readings.
  Evidence: observed compile failure in `E2ESystemQueriesO0` before
  implementation; added `tests/e2e/stdlib/system_queries.joyeer` (including
  concurrent `spawn` tasks), `tests/e2e/stdlib/system_clock_math.joyeer`,
  `tests/lib/System/queries.joyeer`, and
  `ModuleServiceTest.MonotonicNanosecondsDoesNotAllocateOnAnyPlatform`.
- [x] Implement `monotonicNanoseconds()` on Windows in
  [queries_windows.joyeer](../../lib/System/queries_windows.joyeer) using
  `QueryPerformanceCounter` and `QueryPerformanceFrequency` with overflow-safe
  quotient/remainder arithmetic (`q * 1_000_000_000 + (r * 1_000_000_000) / freq`).
  Evidence: `E2ESystemQueriesO0`, `E2ESystemQueriesO2`, `E2ESystemClockMath`,
  `ModuleServiceTest.MonotonicNanosecondsDoesNotAllocateOnAnyPlatform`, and
  `fern test --module SystemTests` passed on Windows ARM64.
- [ ] Implement `monotonicNanoseconds()` on Linux and macOS in
  [queries_posix.joyeer](../../lib/System/queries_posix.joyeer) using
  `clock_gettime(CLOCK_MONOTONIC)` without per-call heap allocation.
  (Implemented and verified for Linux/macOS IR & zero-allocation in
  `ModuleServiceTest.TheSystemLibraryChecksForEveryTargetPlatform` and
  `ModuleServiceTest.MonotonicNanosecondsDoesNotAllocateOnAnyPlatform`; awaiting
  native Linux and macOS runtime execution.)

### Phase 2: Pure-Joyeer `Benchmark` standard module

- [x] Create `benchmark/Benchmark/` and wire it into
  [CMakeLists.txt](../../CMakeLists.txt) and
  [stageStandardLibrary.cmake](../../scripts/cmake/stageStandardLibrary.cmake) so
  it stages into `<toolchain>/lib/Benchmark` and `lib/index.toml` without
  shipping test-only artifacts in release packages.
  Evidence: staged in Debug and Release trees; `StageReleaseScriptTests` and
  `DebugInstallerRelocatesStandardLibrary` passed.
- [x] Design and implement the registration and execution API using top-level
  function values (no closures or compiler changes required in v1):
  - `BenchmarkCase` (`name`, optional `setUp`/`tearDown`, `run: (Int): Int`
    returning a checksum across a non-inlined boundary to defeat dead-code
    elimination, and optional `expectedChecksum: Int?`).
  - Warmup, automatic iteration calibration (doubling iterations until a sample
    meets `--min-sample-ms`), in-process nanosecond timing, and summary
    percentiles (`min`, `p25`, `median`, `p75`, `p90`, `p99`, `max`).
  Evidence: `benchmark/Benchmark/{stats,format,benchmark}.joyeer`.
- [x] Implement CLI argument handling (`--list`, `--filter <name>`,
  `--warmup <n>`, `--samples <n>`, `--min-sample-ms <ms>`, `--smoke`,
  `--format jsonl|csv`) and structured single-line `stdout` reporting, exiting
  non-zero on invalid flags or checksum mismatch. Example JSONL line:
  ```json
  {"name":"array_append_growth","iterations":1000,"samples_ns":[...],"min_ns":...,"median_ns":...,"p90_ns":...,"p99_ns":...,"checksum":8224000}
  ```
  Evidence: `BenchmarkModule.ListCases`, `BenchmarkModule.InvalidFlag`, and
  `BenchmarkModule.ChecksumMismatch` passed.
- [x] Add pass/fail unit tests for argument parsing, calibration math,
  percentile/statistics calculation, and checksum failure handling under
  `tests/benchmark/` and register those unit tests with CTest.
  Evidence: `BenchmarkModule.UnitTests` passed.

### Phase 3: Unified Python driver and Swift-style reports

- [x] Create `benchmark/driver.py` (Python 3.9+ stdlib, argument-array
  `subprocess.run` only) with `build`, `run`, `compare`, and `report`
  subcommands.
  Evidence: [benchmark/driver.py](../../benchmark/driver.py).
- [x] Implement `build`: compile selected suites (`all`, `arrays`, `dicts`,
  `strings`, `concurrency`, `equality`) at `-O0` and `-O2` into a new output
  directory and emit `manifest.json` (git commit, compiler paths, host OS/CPU,
  `executable_bytes`).
  Evidence: `benchmark/driver.py build --suite all --profiles O0,O2` built and
  smoke-verified all 10 binaries (20 cases) on Windows ARM64.
- [x] Implement `run`: invoke benchmark binaries per case via `--filter` for
  process isolation (with an optional `--in-process` mode), support both single
  baseline capture and interleaved A/B paired runs, parse `stdout` JSONL/CSV
  lines, verify checksums, and persist a versioned `report.json`.
  Evidence: `BenchmarkDriverTests` and live 20-case A/B run on Windows ARM64.
- [x] Implement `compare` and `report`: compute paired median ratios and
  deterministic Bootstrap 95% confidence intervals, and render `text`, `json`,
  and Swift `compare_perf_tests.py`-style `markdown` tables grouped into
  **Regressions**, **Improvements**, and **Within Noise & Unchanged**
  (marking noise-band deltas and reporting `executable_bytes` changes), plus an
  optional `--fail-on-regression` exit code flag.
  Evidence: `BenchmarkDriverTests` and live Markdown report run on Windows ARM64.
- [x] Add unit tests under `tests/benchmark/` testing JSONL/CSV parsing, A/B
  pairing, deterministic bootstrap intervals, checksum rejection, and Markdown
  report rendering with mocked subprocess outputs.
  Evidence: `BenchmarkDriverTests` CTest passed.

### Phase 4: Incremental workload migration

- [x] Pilot the migration on the 5 array workloads, keeping their independent
  checksums and separating setup from the timed loop.
  Evidence: [suite_arrays.joyeer](../../benchmark/workloads/suite_arrays.joyeer)
  built and passed smoke/checksum verification at `-O0` and `-O2`.
- [x] Compare old vs. migrated array results on one machine to confirm matching
  directional behavior and reduced measurement noise.
  Evidence: Windows ARM64 comparison showed in-process timing removed ~30–47 ms
  of Windows process-launch overhead on shorter array cases (`array_linear_drain`
  21.5 ms vs 68.7 ms, `array_remove_last` 24.9 ms vs 62.6 ms, `array_index`
  38.6 ms vs 65.4 ms) while `array_append_growth` matched (~186 ms vs ~179 ms).
- [x] Migrate the `dicts`, `strings`, `concurrency`, and `equality` workloads
  onto `Benchmark` + `benchmark/driver.py`.
  Evidence: `suite_dicts.joyeer`, `suite_strings.joyeer`,
  `suite_concurrency.joyeer`, and `suite_equality.joyeer` all built and passed
  smoke + 20-case A/B run via `benchmark/driver.py`.
- [x] Retire the redundant per-workload Python scripts and superseded single-file
  workloads, and update [benchmark/README.md](../../benchmark/README.md) with
  the unified workflow and report schema.
  Evidence: removed `benchmark_{arrays,dicts,strings,equality,concurrency}.py`
  and the 27 superseded `.joyeer` workload/prototype files, re-pointed
  `benchmark_addressor.py` to `benchmark/driver.py`, and updated
  `benchmark/README.md` and `docs/impl/supported-features.md`.

### Phase 5: Optional follow-ups (separate decisions)

- [ ] Capture child-process `MAX_RSS` in `benchmark/driver.py` (POSIX
  `getrusage(RUSAGE_CHILDREN)` / Windows `GetProcessMemoryInfo`) alongside
  timing, with zero runtime allocator hot-path overhead.
- [ ] Evaluate adding a compiler-level `blackBox<T>` barrier (requiring its own
  spec amendment, `language-designer` review, and `ir-backend-reviewer` review)
  for sub-microsecond microbenchmarks where checksum accumulation is awkward.
- [ ] Add an optional `--perf` mode in `benchmark/driver.py` on Linux to record
  hardware `instructions:u`, `cycles:u`, and `branch-misses` alongside wall
  time to mitigate code-alignment jitter.

## Key risks and constraints

- **Windows clock precision and overflow.** Windows must use
  `QueryPerformanceCounter` rather than `GetTickCount64`. Direct
  `ticks * 1_000_000_000 / freq` overflows `Int` under large uptimes, so
  conversion must split quotient and remainder (or measure relative to a first
  reading).
- **Zero runtime hot-path regression.** Phases 1–4 do not touch
  [allocator.joyeer](../../lib/Runtime/core/allocator.joyeer) or runtime hot
  paths. Any future allocation-count tracking must be verified with
  `runtime-benchmark` to introduce zero regression.
- **No-closure compatibility.** Registering top-level function values
  (`BenchmarkCase`) works with the current language surface immediately; a
  closure convenience overload can be added later once closures land in
  [plan 0014](0014-systems-language-readiness.md).

## Open questions

To be settled in decision 0040:

- **Canonical wire format on `stdout`.** JSONL (self-describing, extensible,
  easy to version) versus Swift-style fixed-column CSV (compact, grep-friendly),
  or supporting both with JSONL as the default for `driver.py`.
- **Zero-allocation nanosecond clock mechanism.** How `System` reads OS clock
  structs (`LARGE_INTEGER` / `timespec`) without heap allocation (e.g., an
  authorized stack buffer, a runtime helper, or caller-owned scratch storage).
- **Default sampling parameters.** Warmup count, sample count, minimum sample
  duration, and bootstrap resample count/seed.
- **Release packaging boundary.** Whether `benchmark/Benchmark/` is staged only
  in build/developer toolchains or also included in released standard modules.

## Out of scope

- Building a `fern bench` subcommand or `bench` module kind in Fern (Python
  `benchmark/driver.py` is the chosen orchestration and reporting tool).
- Replacing [runtime_benchmark.cpp](../../benchmark/runtime/runtime_benchmark.cpp)
  (which measures `JoyeerRuntime` through its exported C ABI against the frozen
  C runtime) or
  [indirect-benchmark.c](../../benchmark/c-interop/indirect-benchmark.c).
- Adding timing gates to CTest or `scripts/validate.py` (any smoke check
  validates build and checksums only).
- Adding a per-allocation counter to the runtime allocator hot path.
- Building a web dashboard or hosted cross-commit history service.
- Cross-language benchmark suites comparing Joyeer against C, Rust, or Swift.

## Progress log

Newest first, one line per iteration.

- 2026-12-02: Completed Phases 1–4 on Windows ARM64: amended `specs/18-host.md`
  §18.8 after `language-designer` review, implemented zero-allocation
  `System.monotonicNanoseconds()` on Windows and POSIX (with cross-platform IR
  zero-allocation checks, conversion math tests, and `SystemTests`), created
  and staged `benchmark/Benchmark/` with `BenchmarkModule.*` CTests, built
  `benchmark/driver.py` with `BenchmarkDriverTests`, migrated all five workload
  suites (`suite_{arrays,dicts,strings,concurrency,equality}.joyeer`), retired
  the five redundant per-workload scripts, and updated docs. Native Linux/macOS
  clock execution and optional Phase 5 items remain open.
- 2026-12-02: Superseded removed plan `0015` (which targeted `fern bench`) with
  this Swift-style Python-driver plan, adding the target architecture diagram,
  JSONL wire example, `setUp`/`tearDown` and zero-compiler-change v1 notes, and
  key risks. Every item is open.
- 2026-12-02: Created the plan following Swift's `swift/benchmark` split
  (in-process Joyeer timing + structured `stdout` emission, unified Python
  driver and grouped Markdown comparison reports). Every item is open.
