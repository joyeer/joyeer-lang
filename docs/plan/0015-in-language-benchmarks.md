# 0015: In-language benchmarks

- Status: proposed (updated 2026-12-01)
- Decisions: 0040 "In-language benchmarks" (not written yet; the first todo
  item). Builds on [0020](../decisions/0020-function-values.md) (function
  values), [0028](../decisions/0028-ir-opcode-set.md) (IR opcodes) and
  [0037](../decisions/0037-fern-cache-publication.md) (Fern outputs).
- Spec: [§18.8](../../specs/18-host.md#188-clocks) (clocks); the chapter or
  section that will hold `blackBox` is chosen by decision 0040

## Goal

A Joyeer programmer, or an AI agent, writes a benchmark in Joyeer, runs it
with one Fern command, and gets per-operation times that are stable enough to
compare two changes. Today every workload in [benchmark/workloads/](../../benchmark/README.md)
is a whole program timed from outside by a Python script, so each one must run
for 0.2 s or more to hide process startup, and nothing stops the optimizer from
deleting the measured work. The model is Go's `testing.B` and Rust's
`cargo bench` with criterion: the language supplies the black box, the
standard module supplies calibration and statistics, and the project manager
discovers and runs the benchmarks.

A sketch of the intended shape, to be settled by decision 0040:

```joyeer
import Benchmark

func concat16(bench: inout Bench): Void {
    let left = repeatByte(value: 97, count: 16)   // setup, not timed
    while &bench.next() {                          // timed loop, calibrated
        blackBox(value: left + left)
    }
}

func main(args: [String]): Int {
    var suite = BenchSuite(name: "strings")
    &suite.add(name: "concat 16 B", body: concat16)
    return consume suite.run(args: args)
}
```

The body is a top-level function value, because the language has no closures
yet. The first `next()` call starts the timer, as Go's `b.Loop()` does, so
setup before the loop is not measured.

## Definition of done

- Decision 0040 is `accepted`, after a `language-designer` review of the
  record and of the spec text for `blackBox` and the nanosecond clock.
- `blackBox` has failing-first unit and end-to-end tests. An E2E test shows
  that at `-O2` a loop whose result goes only to `blackBox` is not removed.
  `ir-backend-reviewer` signed off on the new IR operation and its lowering.
- `System` has a monotonic nanosecond clock on Windows, Linux and macOS. On
  each platform its measured resolution is 1 µs or finer, and reading it does
  not allocate on the heap.
- A `Benchmark` standard module calibrates iteration counts, runs warmup and
  samples, and reports min, median and median absolute deviation in ns/op.
  It prints a human table and a versioned JSON report, documented in a new
  `docs/impl/benchmark.md`.
- Fern has a `bench` module kind and a `fern bench` command, documented in
  [fern.md](../impl/fern.md) and covered by `Fern.*` CTests.
- `fern bench` compares two runs from saved reports, and compares two
  compilers by interleaving their executables. Both use the paired median
  ratio and deterministic bootstrap interval of
  [benchmark_concurrency.py](../../benchmark/workloads/benchmark_concurrency.py).
- The array, dictionary, string and equality workloads in
  `benchmark/workloads/` run as Fern benchmarks with their checksums. Their per-workload Python scripts
  are removed.
- `scripts/validate.py` runs every benchmark once in smoke mode (one
  iteration, checksums checked, no timing gate), and passes in Debug and
  Release on each supported platform.
- [supported-features.md](../impl/supported-features.md) lists the new
  surface.

## Current state

- **Workloads are whole programs.** [benchmark/workloads/](../../benchmark/README.md)
  holds `.joyeer` programs that print one checksum. Python scripts
  (`benchmark_arrays.py`, `benchmark_dicts.py`, `benchmark_strings.py`,
  `benchmark_equality.py`) wrap `benchmark_concurrency.py`, which builds the
  programs, runs baseline and candidate interleaved, and reports a bootstrap
  interval. Process startup is about 90 ms on Windows.
- **There is no black box.** No library function or intrinsic hides a value
  from the optimizer. Workloads keep their work alive by printing a checksum.
- **The clock is coarse.** `monotonicMilliseconds()`
  ([§18.8](../../specs/18-host.md#188-clocks)) returns milliseconds. On
  Windows it calls `GetTickCount64`, whose resolution is 10 to 16 ms
  ([queries_windows.joyeer](../../lib/System/queries_windows.joyeer)). On
  Linux it makes a raw `clock_gettime` system call instead of using the vDSO
  ([queries_posix.joyeer](../../lib/System/queries_posix.joyeer)). Every
  reading allocates a byte buffer.
- **Fern runs tests, not benchmarks.** Module kinds are `source`, `bin` and
  `test`. `fern test` builds and runs test modules serially and counts
  pass, build-fail and run-fail ([fern.md](../impl/fern.md)). `run` and `test`
  pass arguments after `--` to the child.
- **Programs can read arguments.** `func main(args: [String]): Int` exists
  ([§3](../../specs/03-declarations.md)).
- **Function values exist; closures do not.** A top-level function can be
  stored and called through a `(inout Bench): Void` value
  ([decision 0020](../decisions/0020-function-values.md)). Non-escaping
  closures are
  [plan 0014](0014-systems-language-readiness.md) phase 3.
- **The runtime counts live allocations only.**
  `joyeer_runtime_active_allocations` reports live blocks, not the number of
  allocations made, so per-operation allocation counts are not available.
- **The C++ harness stays.**
  [runtime_benchmark.cpp](../../benchmark/runtime/runtime_benchmark.cpp)
  measures the runtime through its C ABI against the frozen C runtime. It
  measures a different thing and is out of scope.

## Todo

Each item follows the
[feature workflow](../decisions/README.md#workflow-for-a-user-visible-feature).
Phases 2 and 3 can proceed in parallel after phase 1.

Everything benchmark-related lives under [benchmark/](../../benchmark/README.md),
including workloads, harnesses, and the `Benchmark` standard module source at
`benchmark/Benchmark/` (staged by CMake into `<toolchain>/lib/Benchmark`
alongside the standard modules from `lib/`). Only the `Benchmark` module's own
pass/fail unit tests live under `tests/benchmark/`.

### Phase 1: Design

- [ ] Write decision 0040 (`proposed`). It settles every open question
  below, specifies `blackBox`, the clock, the `Benchmark` API, the report
  format, the `bench` module kind and the comparison statistics, and records
  how Swift, Rust, Go and C++ benchmark suites handle each point.
- [ ] Get a `language-designer` review of decision 0040, and resolve its
  findings in the record.
- [ ] Amend [§18.8](../../specs/18-host.md#188-clocks) for the nanosecond
  clock, and add the `blackBox` specification where the record places it.
  Get a `language-designer` review of the spec text.

### Phase 2: Compiler and host primitives

- [ ] Write failing tests for `blackBox`: type checking (generic argument,
  noncopyable argument, linear argument rejected), the IR verifier and the
  LLVM emission in [tests/unittests/](../../tests/unittests/), and an E2E
  fixture in `tests/e2e/` that sums a range into `blackBox` at `-O0` to `-O3`.
  Observe each failure.
- [ ] Add the `blackBox` IR operation through the opcode descriptor table
  ([decision 0028](../decisions/0028-ir-opcode-set.md)), with source
  locations and debug scopes. Lower it to an empty inline-assembly barrier
  that takes the value or its address, so that it costs no instructions
  beyond keeping the value in a register or in memory.
- [ ] Get an `ir-backend-reviewer` review of the operation, the verifier rule
  and the lowering.
- [ ] Write failing `SystemTests` for the nanosecond clock: readings never
  decrease, a 10 ms sleep or busy wait measures between 10 and 1000 ms, and the
  live allocation count is the same before and after a reading.
- [ ] Implement the clock: `QueryPerformanceCounter` and
  `QueryPerformanceFrequency` on Windows, converted without overflow;
  `clock_gettime(CLOCK_MONOTONIC)` on Linux; `clock_gettime_nsec_np` or
  `mach_absolute_time` on macOS. No reading may allocate.
- [ ] Record the clock's resolution and the cost of one reading on each
  platform in `docs/impl/benchmark.md`.

### Phase 3: Benchmark module

- [ ] Create the `Benchmark` standard module under `benchmark/Benchmark/`.
  Register it in the CMake staging that generates the toolchain's
  `lib/index.toml` (staged into `<toolchain>/lib/Benchmark` alongside the
  modules from `lib/`) and in the root workspace, with a pass/fail unit test
  module under `tests/benchmark/`.
- [ ] Write failing module tests for the statistics: median, median absolute
  deviation, and the bootstrap interval with a fixed seed, checked against
  values computed by hand.
- [ ] Implement `Bench`, `BenchSuite`, calibration (double the iteration count
  until one sample is long enough compared with the clock resolution), warmup,
  sampling, and the statistics. Use a deterministic generator, since the
  library has no random numbers.
- [ ] Implement argument parsing: `--filter`, `--samples`, `--min-time`,
  `--smoke` and `--json <file>`. Invalid arguments exit with status 2 and a
  message on stderr.
- [ ] Implement the human table and the JSON report. Document the report
  schema, with a version field, in `docs/impl/benchmark.md`.
- [ ] Add an optional checksum to each benchmark: a run whose checksum
  differs from the expected value fails and reports no timing, as the
  `benchmark/workloads/` scripts require today.

### Phase 4: Fern integration

- [ ] Write failing `Fern.*` CTests for the `bench` kind: manifest
  validation, `fern init --kind bench`, selection with `--module`, a failing
  benchmark returning nonzero, and `--` arguments reaching the child.
- [ ] Add the `bench` module kind and the `fern bench` command. It always
  builds Release, runs selected benchmarks serially, and prints a summary.
  Update [fern.md](../impl/fern.md).
- [ ] Add `fern bench --save-baseline <name>` and `--baseline <name>`, which
  store and compare JSON reports, using the statistics of phase 3. Decision
  0040 settles where the reports are stored, outside the
  [build cache](../decisions/0037-fern-cache-publication.md).
- [ ] Add `fern bench --candidate-compiler <path>`: build each benchmark with
  both compilers into separate output directories, run the executables
  interleaved with alternating order, and report the paired median ratio and
  its bootstrap interval. This replaces the method of
  `benchmark_concurrency.py`.
- [ ] Add `fern bench --smoke --workspace benchmark/workspace.toml` to
  `scripts/validate.py`, after `fern test`, in Debug and Release. Update the
  [validation docs](../building.md#full-platform-validation).

### Phase 5: Migration and acceptance

- [ ] Port the array, dictionary, string and equality workloads in
  `benchmark/workloads/` to `bench` modules in a Fern workspace at
  `benchmark/workspace.toml`, keeping each checksum.
- [ ] On one machine, compare each ported workload with its Python-script
  result, and record both in `docs/impl/benchmark.md`. Explain any ratio that
  differs by more than the bootstrap interval.
- [ ] Remove `benchmark_arrays.py`, `benchmark_dicts.py`,
  `benchmark_strings.py`, `benchmark_equality.py` and the ported programs, and
  update [benchmark/README.md](../../benchmark/README.md). Keep the
  concurrency fixtures and the C++ runtime harness.
- [ ] Update [supported-features.md](../impl/supported-features.md) and the
  [documentation index](../README.md).
- [ ] Get `type-system-reviewer` and `ir-backend-reviewer` reviews of the
  finished change.
- [ ] Run `scripts/validate.py` in Debug and Release on Windows x64, Windows
  ARM64, Linux x86-64, Linux AArch64 and macOS ARM64.
- [ ] Set decision 0040 to `accepted`, move lasting facts to the spec and the
  implementation notes, and delete this plan.

## Open questions

Decision 0040 settles each of these.

- **Where `blackBox` lives.** It could go in the core prelude, like `assert`
  (Rust has `std::hint::black_box`), or in the `Benchmark` module only (Swift
  keeps `blackHole` in its benchmark utilities). Intrinsics are limited to
  authorized runtime units, so the second option needs an authorized wrapper.
- **The `blackBox` signature.** `blackBox<T>(value: T): T` consumes and
  returns the value. A borrowing `blackBox<T>(value: T): Void` only keeps it
  alive and observed. The difference matters for noncopyable values and for
  whether the optimizer may assume the value is unchanged.
- **How the clock avoids allocating.** Options: a stack buffer in `System`
  (needs an authorization), a new runtime export (a change to the runtime C
  ABI), or a reusable scratch buffer passed by the caller.
- **Discovery.** Should benchmarks be registered by hand in `main`, as
  sketched above, or found by an annotation such as `@bench`? An annotation
  changes [§11](../../specs/11-annotations.md), so registration by hand is the
  starting point.
- **Defaults.** Minimum sample time, number of samples, warmup length, and the
  bootstrap resample count and seed.
- **Allocation counts.** Whether to report allocations per operation. That
  needs a total-allocation counter, which conflicts with
  [plan 0014](0014-systems-language-readiness.md)'s item to count allocations
  only in Debug and test builds.
- **Closure form.** When non-escaping closures land, whether to add
  `bench.iterate { ... }` next to the function-value form, or replace it.

## Out of scope

- Instruction-count measurement (Callgrind or `perf stat`) and noise control
  on shared CI machines. They come after a wall-clock harness exists.
- Tracking compile time of the `joyeer` compiler itself, as rustc-perf does.
- A results dashboard or history across commits.
- A suite comparing Joyeer with C, Rust or Swift programs.
- Replacing the C++ runtime harness, which measures the runtime through its C
  ABI against the frozen C runtime.
- A timing gate in `scripts/validate.py`. Smoke mode checks only that
  benchmarks build, run and produce their checksums.

## Progress log

Newest first, one line per iteration.

- 2026-12-01: Placed the planned `Benchmark` standard module under
  `benchmark/Benchmark/` (with its unit tests under `tests/benchmark/`)
  instead of `lib/Benchmark/`, removing the `lib/` exception. Every item
  is still open.
- 2026-11-30: Moved `tests/perf/` and the runtime and C-interop benchmark
  harnesses to `benchmark/`, and pointed the plan's paths there. Every item
  is still open.
- 2026-11-30: Created the plan. Every item is open.
