# Benchmarks

These are not tests, and none is registered with CTest. They measure the runtime and the generated
code so a change (decision 0017, thread safety, and the collection and equality decisions since) can
be compared against a baseline on the same machine and configuration.

| Directory | Contents |
|---|---|
| [runtime/](runtime/) | `runtime_benchmark.cpp`: the runtime measured through its C ABI |
| [c-interop/](c-interop/) | `indirect-benchmark.c`: an indirect call from Joyeer against the same loop in C |
| [workloads/](workloads/) | Joyeer programs that print one checksum, the Python scripts that build and compare them, and the `array-addressor-probe` tool |

The CMake targets are defined in [CMakeLists.txt](CMakeLists.txt). Plain names of `.joyeer`
programs and `.py` scripts below are in `workloads/`.

- `runtime_benchmark` (`cmake --build <dir> --target runtime-benchmark`, a Release build): strings,
  arrays, dictionaries and the raw allocator, in nanoseconds per operation.
- `alloc_heavy.joyeer` and `print_heavy.joyeer`: compile with `joyeer -O2 -o <exe> <file>` and time
  the executable, redirecting `print_heavy`'s output to a file or the null device.
- The size of the compiled `tests/e2e/hello.joyeer` executable at `-O2`.
- `task_churn.joyeer` (2048 tasks, batches of 64) and `channel_throughput.joyeer`
  (100000 messages, capacity 64): section 21 migration baselines. Build both profiles with
  `python benchmark/workloads/benchmark_concurrency.py build --debug-compiler <debug-joyeer>
  --release-compiler <release-joyeer> --output-dir <new-directory>`. The directory must not
  already exist, so the baseline executables cannot be overwritten accidentally.

- `array_*.joyeer` and `benchmark_arrays.py` ([decision 0026](../docs/decisions/0026-library-array.md)): growth by appending, `a[i]` reads and
  writes including a nested array, `removeLast` drains, nested destruction (`[[String]]` build, copy, drop) and
  the linear drain of `[JoinHandle<Int>]`. The script reuses `benchmark_concurrency.py` (same `build` and
  `measure` commands, same interleaved paired comparison and bootstrap) with its own workloads. Each program
  prints one checksum, computed independently in Python, and a run with another output is rejected.

- `array_index_flat`/`array_index_library` and `array_drop_flat`/`array_drop_library` with
  `benchmark_addressor.py` (decision 0026): the builtin array against a minimal library array
  (`array_buffer_prelude.joyeer`), built by the `array-addressor-probe` tool
  (`cmake --build <dir> --target array-addressor-probe`, defined when `JOYEER_BUILD_UNITTESTS` is on), which supplies
  the library through the collections-prelude test seam. To compare the actual product switch instead,
  pass `--compiler <builtin-joyeer> --candidate-compiler <library-joyeer>` instead of `--probe`.
  The same flat program is then compiled by each compiler. `--workload index|drop`, `--debug none|lines|full`. The report treats the builtin
  array as the baseline, so a ratio above 1 is a cost of the library array. The results and the gate numbers are in
  decision 0026, Section 4.

- `dict_*.joyeer` and `benchmark_dicts.py` ([decision 0027](../docs/decisions/0027-library-dict.md)): Int-key lookup at sizes 1, 4, 16 and
  64 (strict reads, `get` hits and misses), String-key lookup at sizes 4 and 16, insertion with growth to 16 and
  replacement, a four-entry literal with a duplicate key, and nested destruction of `[String: [Int]]`. The same
  `build` and `measure` commands as `benchmark_arrays.py`; each program prints one checksum computed independently in
  Python. Each program runs for 0.2 s or more at `-O2` on a desktop x64 machine, so process startup (about 90 ms on
  Windows) does not dilute the ratios. The `prototype` command (0027, stage 3) builds each program except the literal against its `*_table` twin,
  written over the role-less `Table<K, V>` of `dict_table_prelude.joyeer` with explicit method calls, through
  `array-addressor-probe` with the prelude appended to `lib/Runtime/collections.joyeer`, and measures the pair. Its
  result is a go or no-go verdict only; the gates of 0027 bind at the switch.

- `string_*.joyeer` and `benchmark_strings.py` (decision 0028, stage 3): a `text.count`/`text[i]` byte loop,
  concatenation, equality and ordering, and `utf8()`. The same `build` and `measure` commands as
  `benchmark_arrays.py`; each program prints one checksum computed independently in Python. The baseline is a
  compiler from before stage 3, whose String operations were IR opcodes.

- `equality_*.joyeer` and `benchmark_equality.py` (decision 0031, plan 0012 phase 4): scalar and `String` `==`/`!=`
  (the same program for both compilers), array `==` through `arrayEqual`, and derived struct `==`. A compiler from
  before `Equatable` cannot express the last two, so `build --variant baseline` compiles their hand-written twins
  (`equality_arrays_loop.joyeer`, `equality_derived_fields.joyeer`); `build --variant candidate` compiles the
  originals. `measure` is the shared interleaved paired comparison. Each program prints one checksum computed
  independently in Python.

Record the numbers in the decision or the pull request that changes the runtime, with the machine,
the operating system and the build configuration.

### R0 on Windows x64

On 2026-11-27, the `456b78d9` harness was compiled once with
`cl /O2 /Ob2 /MT` and linked against the frozen C runtime and the
`00b245a3` Release Joyeer archive on an AMD EPYC 7763. The C runtime
used the same flags and did not include `entry.c`. Fifteen full pairs
alternated A/B order on one pinned core; minima and medians agree
within about 1% in every row.

| Benchmark | C median (ns/op) | Joyeer median (ns/op) | Joyeer / C |
|---|---:|---:|---:|
| String equal, equal, 16 B | 5.63 | 5.63 | 1.00 |
| String compare, last byte differs, 16 B | 5.32 | 6.26 | 1.18 |
| String concat + destroy, 16 B | 43.50 | 21.97 | 0.51 |
| String clone + destroy, 16 B | 40.80 | 18.81 | 0.46 |
| String equal, equal, 1024 B | 33.90 | 33.88 | 1.00 |
| String compare, last byte differs, 1024 B | 34.35 | 34.56 | 1.01 |
| String concat + destroy, 1024 B | 74.11 | 40.89 | 0.55 |
| String clone + destroy, 1024 B | 57.08 | 28.13 | 0.49 |
| Array append, grow from empty (`Int`) | 8.88 | 9.27 | 1.04 |
| Array clone + destroy, 1000 elements with callbacks | 5.72 | 3.13 | 0.55 |
| Dictionary set, 1000 distinct `Int` keys | 1394.60 | 1370.00 | 0.98 |
| Dictionary find, last of 1000 `Int` keys | 2806.00 | 2658.75 | 0.95 |

Both ordering implementations call the same `libvcruntime` `memcmp`
and run nearly the same instructions on the negative-result path. Moving
the C comparator from 64-byte alignment to offsets 16, 32, or 48 changed
its cost from 5.32 to 5.95 ns/op at every offset, so the 6.26 ns Joyeer
result is 1.05 times C there. Shifting C equality had the reverse effect:
6.26 ns/op versus the original 5.63. No runtime change or exception was
needed for these placement effects.

### R0 on Linux x86-64

On 2026-11-28, both benchmark executables ran natively on the same AMD EPYC
9V74 KVM guest (Ubuntu 24.04.5, kernel `6.12.115-adc.2`, glibc 2.39,
transparent huge pages in `madvise` mode). GCC/G++ 13.3.0 built the frozen
`456b78d9` C `runtime.c` and one harness object at `-O2`. Each executable
linked that harness object against its own runtime with GNU ld 2.42.
The `6dc9e736` candidate was emitted as x86-64 ELF at `-O2 -g0` by the
unmodified runtime sources and compiler built on AArch64 WSL2. The installed
LLVM 22.1.8 X86 backend was registered and selected with a temporary
build-only shim; execution and timing did not use emulation. This is native
benchmark evidence, not a new full native compiler validation.

The repeat below used the original unpadded executables, pinned to CPU 1
for 15 full pairs, reversing A/B order each round. Each value summarizes
the harness's best of seven repetitions per run. Both smokes and every
full run exited successfully with a balanced allocator.

| Benchmark | C median/min (ns/op) | Joyeer median/min (ns/op) | Joyeer / C median/min |
|---|---:|---:|---:|
| String equal, equal, 16 B | 3.84 / 3.83 | 3.56 / 3.55 | 0.927 / 0.927 |
| String compare, last byte differs, 16 B | 4.36 / 4.10 | 4.63 / 4.36 | 1.062 / 1.063 |
| String concat + destroy, 16 B | 16.80 / 16.66 | 14.77 / 14.48 | 0.879 / 0.869 |
| String clone + destroy, 16 B | 13.62 / 13.51 | 12.11 / 11.48 | 0.889 / 0.850 |
| String equal, equal, 1024 B | 12.32 / 12.22 | 12.73 / 12.60 | 1.033 / 1.031 |
| String compare, last byte differs, 1024 B | 10.82 / 10.64 | 10.71 / 10.53 | 0.990 / 0.990 |
| String concat + destroy, 1024 B | 42.08 / 41.18 | 31.36 / 30.94 | 0.745 / 0.751 |
| String clone + destroy, 1024 B | 21.04 / 20.74 | 20.18 / 19.74 | 0.959 / 0.952 |
| Array append, grow from empty (`Int`) | 7.00 / 6.32 | 4.03 / 3.99 | 0.576 / 0.631 |
| Array clone + destroy, 1000 elements with callbacks | 3.02 / 3.02 | 2.74 / 2.74 | 0.907 / 0.907 |
| Dictionary set, 1000 distinct `Int` keys | 559.64 / 559.08 | 210.60 / 209.64 | 0.376 / 0.375 |
| Dictionary find, last of 1000 `Int` keys | 1369.64 / 1362.31 | 387.61 / 387.40 | 0.283 / 0.284 |

The first 15 pairs passed all median ratios but missed the short unequal
compare by minimum (4.37 / 3.91 ns, ratio 1.118). The C minimum did not
recur. A diagnostic relink of the same objects matched the comparator
entry offsets modulo 64, verified the function bodies and glibc were
unchanged, and ran 15 full pairs per placement alongside the unpadded
repeat. None of the 60 placement-matched compare pairs exceeded 1.10.

| Matched offset | C median/min (ns/op) | Joyeer median/min (ns/op) | Joyeer / C median/min |
|---|---:|---:|---:|
| 0 | 4.37 / 4.09 | 4.06 / 3.64 | 0.929 / 0.890 |
| 16 | 4.36 / 4.09 | 4.36 / 4.09 | 1.000 / 1.000 |
| 32 | 4.69 / 4.64 | 4.37 / 4.09 | 0.932 / 0.881 |
| 48 | 4.90 / 4.64 | 4.64 / 4.37 | 0.947 / 0.942 |

The unpadded repeat passes all rows by both median and minimum. The
placement sweep shows layout sensitivity, but does not prove that entry
alignment alone caused the original miss. No code change or performance
exception was used. The Windows ARM64 tuning does not change the Linux
x86-64 Release instructions or relocations in any of the five runtime
archive members.

### R0 on Windows ARM64

On 2026-11-28, a Snapdragon X Elite X1E80100 running Windows 11 build 26730
compared the `456b78d9` C runtime with the `6dc9e736` Release Joyeer archive
(LLVM 22.1.8). MSVC ARM64 14.52.37025 compiled `runtime.c` and one harness
object with `/O2 /Ob2 /MT`; the same harness object linked against each
runtime. The first run used 15 full pairs pinned to CPU 3, reversing A/B
order each round. Every run exited successfully with a balanced allocator.

| Benchmark | C median/min (ns/op) | Joyeer median/min (ns/op) | Joyeer / C median/min |
|---|---:|---:|---:|
| String equal, equal, 16 B | 4.07 / 3.43 | 4.79 / 4.48 | 1.177 / 1.306 |
| String compare, last byte differs, 16 B | 4.15 / 3.46 | 4.59 / 4.08 | 1.106 / 1.179 |
| String concat + destroy, 16 B | 40.74 / 35.09 | 28.40 / 25.75 | 0.697 / 0.734 |
| String clone + destroy, 16 B | 35.23 / 29.15 | 27.40 / 26.57 | 0.778 / 0.911 |
| String equal, equal, 1024 B | 49.75 / 43.78 | 49.68 / 34.94 | 0.999 / 0.798 |
| String compare, last byte differs, 1024 B | 48.13 / 44.77 | 47.58 / 31.35 | 0.989 / 0.700 |
| String concat + destroy, 1024 B | 85.83 / 71.26 | 112.37 / 69.36 | 1.309 / 0.973 |
| String clone + destroy, 1024 B | 65.49 / 59.91 | 87.60 / 83.85 | 1.338 / 1.400 |
| Array append, grow from empty (`Int`) | 13.80 / 9.51 | 12.83 / 10.56 | 0.930 / 1.110 |
| Array clone + destroy, 1000 elements with callbacks | 3.36 / 3.06 | 1.81 / 1.79 | 0.539 / 0.585 |
| Dictionary set, 1000 distinct `Int` keys | 609.00 / 606.00 | 185.80 / 184.70 | 0.305 / 0.305 |
| Dictionary find, last of 1000 `Int` keys | 1392.60 / 1184.80 | 333.75 / 318.60 | 0.240 / 0.269 |

An independent ten-round run on that core with the same unmodified
executables reproduced the short equality/ordering misses (1.110 and
1.114 by median) and 1024-byte concat and clone misses (1.303 and 1.359
by median). The array append miss did not reproduce (1.009 by median,
0.745 by minimum).

#### Windows ARM64 tuning

Short comparisons cover 8 to 16 bytes with two unaligned word loads per
input, and order the first differing word by its bytes. Medium
concatenation interleaves 64-byte copies when both inputs are 256 to 4096
bytes. The allocation counter uses relaxed atomic updates on this target
only; the locks and thread lifecycle keep their original ordering.

The final Windows-only build from `6dc9e736` plus these changes was linked
against the same harness. A transitional build on CPU 3 passed all median
ratios but produced several minimum misses in an unstable clock period;
an earlier candidate on CPU 8 also had a 1.191 median for 1024-byte
concat. The final unpadded build, 15 full pairs pinned to CPU 8 with
alternating order, meets the threshold by both median and minimum.
All runs finished with a balanced allocator, and no exceptions were used.

| Benchmark | C median/min (ns/op) | Joyeer median/min (ns/op) | Joyeer / C median/min |
|---|---:|---:|---:|
| String equal, equal, 16 B | 7.62 / 7.61 | 5.92 / 5.92 | 0.777 / 0.778 |
| String compare, last byte differs, 16 B | 7.62 / 7.61 | 6.77 / 6.77 | 0.888 / 0.890 |
| String concat + destroy, 16 B | 70.40 / 70.30 | 54.33 / 47.87 | 0.772 / 0.681 |
| String clone + destroy, 16 B | 63.66 / 63.58 | 54.25 / 54.18 | 0.852 / 0.852 |
| String equal, equal, 1024 B | 88.17 / 88.10 | 89.03 / 88.93 | 1.010 / 1.009 |
| String compare, last byte differs, 1024 B | 87.32 / 87.23 | 89.00 / 88.95 | 1.019 / 1.020 |
| String concat + destroy, 1024 B | 159.16 / 158.94 | 171.36 / 163.51 | 1.077 / 1.029 |
| String clone + destroy, 1024 B | 117.85 / 117.75 | 129.03 / 126.31 | 1.095 / 1.073 |
| Array append, grow from empty (`Int`) | 22.95 / 22.33 | 21.47 / 20.12 | 0.936 / 0.901 |
| Array clone + destroy, 1000 elements with callbacks | 8.84 / 8.83 | 5.17 / 5.17 | 0.585 / 0.586 |
| Dictionary set, 1000 distinct `Int` keys | 1746.20 / 1743.20 | 531.70 / 478.90 | 0.304 / 0.275 |
| Dictionary find, last of 1000 `Int` keys | 3413.00 / 3410.50 | 902.40 / 899.85 | 0.264 / 0.264 |

### R0 on macOS ARM64

On 2026-11-28 on a native Apple M3 Pro (`Mac15,6`, macOS 27.0.1 build 26A434),
the frozen `456b78d9` C runtime and its benchmark harness were built with
Apple Clang 21.0.0 at `-O2` against SDK 26.5. The same harness object was
linked against C and against the `513aeed1` Release Joyeer runtime with the
Mach-O and string comparison fixes applied (LLVM/LLD 22.1.8, deployment
target 26.5). The full workload ran for 15 interleaved rounds per comparison,
reversing A/B order each round. Each round reports the best of seven
repetitions; every run finished with a balanced allocator.

| Benchmark | C median/min (ns/op) | Joyeer median/min (ns/op) | Median/min ratio |
|---|---:|---:|---:|
| String equal, equal, 16 B | 1.81/1.73 | 1.82/1.73 | 1.006/1.000 |
| String compare, last byte differs, 16 B | 2.38/2.35 | 2.39/2.25 | 1.004/0.957 |
| String concat + destroy, 16 B | 14.06/13.97 | 11.41/11.18 | 0.812/0.800 |
| String clone + destroy, 16 B | 11.41/11.31 | 8.76/8.61 | 0.768/0.761 |
| String equal, equal, 1024 B | 22.35/22.20 | 22.03/21.68 | 0.986/0.977 |
| String compare, last byte differs, 1024 B | 22.41/22.19 | 22.47/22.35 | 1.003/1.007 |
| String concat + destroy, 1024 B | 35.66/35.59 | 28.78/28.70 | 0.807/0.806 |
| String clone + destroy, 1024 B | 30.61/30.36 | 17.12/17.08 | 0.559/0.563 |
| Array append, grow from empty (`Int`) | 3.34/3.24 | 3.37/3.22 | 1.009/0.994 |
| Array clone + destroy, 1000 elements with callbacks | 1.53/1.53 | 1.50/1.50 | 0.980/0.980 |
| Dictionary set, 1000 distinct `Int` keys | 323.62/322.12 | 145.46/143.17 | 0.449/0.444 |
| Dictionary find, last of 1000 `Int` keys | 622.73/622.56 | 261.69/261.19 | 0.420/0.420 |

Before the string change, 11 rows already met the 10% limit. The 16-byte
unequal compare was 2.47 against C's 2.22 ns/op (1.113 by median and minimum).
In a separate quick sweep, relinking at offsets 0 through 112 in 16-byte
steps within a 128-byte cache line did not change those medians. At every
offset the updated runtime took 2.22 ns/op: it handles nonzero `memcmp`
results separately from the length tie-break, with no size-specific
path. The full run above used the normal Release archive without linker
padding. All rows passed without a performance exception.

### R0 on Linux AArch64

On 2026-11-28, on Oryon AArch64 under Ubuntu 26.04.1/WSL2, the `456b78d9` R0
harness was compiled once with GCC 15.2 `-O2`, then linked against its C
runtime (`runtime.c`, also `-O2`) and the `a362c88` Release Joyeer archive.
Fifteen interleaved rounds pinned to CPU 3 reversed A/B order each round.
Values are ns/op; medians and minima summarize the harness's best of seven
repetitions per round. Every run exited successfully with a balanced allocator.

| Benchmark | C median | Joyeer median | Ratio | C min | Joyeer min |
|---|---:|---:|---:|---:|---:|
| String equal, equal, 16 B | 2.04 | 2.02 | 0.99 | 2.01 | 2.01 |
| String compare, last byte differs, 16 B | 2.51 | 2.26 | 0.90 | 2.51 | 2.25 |
| String concat + destroy, 16 B | 16.15 | 14.87 | 0.92 | 16.12 | 14.81 |
| String clone + destroy, 16 B | 16.19 | 14.63 | 0.90 | 16.12 | 14.42 |
| String equal, equal, 1024 B | 13.49 | 13.21 | 0.98 | 13.36 | 13.10 |
| String compare, last byte differs, 1024 B | 13.99 | 13.72 | 0.98 | 13.86 | 13.61 |
| String concat + destroy, 1024 B | 41.96 | 41.00 | 0.98 | 41.80 | 40.64 |
| String clone + destroy, 1024 B | 27.66 | 39.07 | 1.41 | 26.78 | 31.75 |
| Array append, grow from empty (`Int`) | 3.28 | 7.10 | 2.16 | 3.27 | 7.03 |
| Array clone + destroy, 1000 elements with callbacks | 1.78 | 2.03 | 1.14 | 1.78 | 2.03 |
| Dictionary set, 1000 distinct `Int` keys | 386.90 | 758.60 | 1.96 | 386.80 | 758.50 |
| Dictionary find, last of 1000 `Int` keys | 629.35 | 1506.45 | 2.39 | 629.25 | 1501.65 |

This does not satisfy the 10% gate. AArch64 disassembly shows the candidate
append includes a division for the explicit overflow precheck in `byteCount`,
which the C baseline checks with multiply-high. It is a profiling lead, not
proof that the precheck accounts for all the gaps. The Linux x86-64 and macOS
ARM64 results are separate.

#### Collection hot-path follow-up

A second run used the same `456b78d9` harness object for the C baseline,
unchanged Joyeer runtime, and updated Joyeer runtime. All three ran for
15 interleaved rounds pinned to CPU 3, reversing the run order every round.
The dictionary scan checks the last entry address once and increments by
stride; the integer-key path does not reload the search key on each iteration.
Array append uses Joyeer's checked multiplication instead of a redundant
division and copies eight-byte elements directly. No allocator changes or
performance exceptions were used.

| Benchmark | C median (ns/op) | Before | After | After / C |
|---|---:|---:|---:|---:|
| String clone + destroy, 1024 B | 34.17 | 48.85 | 38.93 | 1.14 |
| Array append, grow from empty (`Int`) | 3.87 | 8.92 | 7.17 | 1.85 |
| Array clone + destroy, 1000 elements with callbacks | 2.09 | 2.38 | 2.38 | 1.14 |
| Dictionary set, 1000 distinct `Int` keys | 454.40 | 891.00 | 174.30 | 0.38 |
| Dictionary find, last of 1000 `Int` keys | 743.20 | 1779.40 | 314.90 | 0.42 |

Both dictionary rows now pass the gate. The other seven R0 rows remained
within the gate, but the three slower rows above still fail it. Their minima
also exceed the corresponding C minima by more than 10%.
An exploratory Linux `mremap` fast path reduced the append cost further in
quick runs, but it still exceeded the limit and did not improve either clone
row. The shipped allocator was left unchanged.

#### Array callback walk

The same frozen harness was run again for 15 interleaved rounds pinned to
CPU 3. The clone and reverse destroy loops now check address bounds once on
their normal path. No append, allocator, or ABI changes from this experiment
were retained.

| Benchmark | C median (ns/op) | Before | After | After / C |
|---|---:|---:|---:|---:|
| String clone + destroy, 1024 B | 33.56 | 40.89 | 38.71 | 1.15 |
| Array append, grow from empty (`Int`) | 3.87 | 7.55 | 7.67 | 1.98 |
| Array clone + destroy, 1000 elements with callbacks | 2.09 | 2.38 | 1.80 | 0.86 |
| Dictionary set, 1000 distinct `Int` keys | 454.30 | 174.80 | 177.10 | 0.39 |
| Dictionary find, last of 1000 `Int` keys | 744.35 | 314.90 | 314.25 | 0.42 |

Array clone/destroy now clears the 10% limit; both remaining misses
also exceed their paired C minima. All seven other rows stayed within
the limit in this run.

#### Allocator growth and class indexing

On 2026-11-28, on Oryon AArch64 under Ubuntu 26.04.1/WSL2
(`6.18.58.1-microsoft-standard-WSL2`), the same `456b78d9` harness object
was linked against frozen C and the before/after Release Joyeer archives.
The harness and C baseline were built with GCC 15.2 `-O2`; the candidate
is `de885a9` plus the allocator changes, built with LLVM 22.1.8 at `-O2`.
Each executable ran the full workload for 15 rounds on CPU 3, reversing
the order each round. The kernel's transparent huge page mode was
`madvise`. Every run exited successfully with a balanced allocator.

| Benchmark | C median/min (ns/op) | Before median/min | After median/min | After / C median/min |
|---|---:|---:|---:|---:|
| String equal, equal, 16 B | 2.40 / 2.36 | 2.39 / 2.37 | 2.40 / 2.36 | 1.000 / 1.000 |
| String compare, last byte differs, 16 B | 2.97 / 2.95 | 2.68 / 2.66 | 2.67 / 2.66 | 0.899 / 0.902 |
| String concat + destroy, 16 B | 20.36 / 19.46 | 18.88 / 18.02 | 18.50 / 17.23 | 0.909 / 0.885 |
| String clone + destroy, 16 B | 20.38 / 19.12 | 18.55 / 17.10 | 18.58 / 17.00 | 0.912 / 0.889 |
| String equal, equal, 1024 B | 16.73 / 16.07 | 16.69 / 15.82 | 16.49 / 15.59 | 0.986 / 0.970 |
| String compare, last byte differs, 1024 B | 17.47 / 16.48 | 17.08 / 16.28 | 17.41 / 16.08 | 0.997 / 0.976 |
| String concat + destroy, 1024 B | 54.04 / 49.97 | 53.46 / 46.40 | 58.04 / 54.10 | 1.074 / 1.083 |
| String clone + destroy, 1024 B | 35.46 / 32.69 | 41.18 / 37.34 | 27.70 / 25.60 | 0.781 / 0.783 |
| Array append, grow from empty (`Int`) | 3.88 / 3.84 | 7.05 / 6.90 | 3.59 / 3.54 | 0.925 / 0.922 |
| Array clone + destroy, 1000 elements with callbacks | 2.09 / 2.09 | 1.80 / 1.80 | 1.79 / 1.79 | 0.856 / 0.856 |
| Dictionary set, 1000 distinct `Int` keys | 454.40 / 454.20 | 181.00 / 165.50 | 182.80 / 166.20 | 0.402 / 0.366 |
| Dictionary find, last of 1000 `Int` keys | 743.50 / 738.85 | 314.25 / 314.05 | 313.85 / 313.55 | 0.422 / 0.424 |

Both previously failing rows pass without an exception. The array code is
unchanged: opportunistic Linux mapping reservation and remapping avoid growth
copies. The allocator computes the same small classes with constant shifts
instead of a variable division; it does not specialize string clone for the
benchmark size. Neither change removes arithmetic overflow checks.

The Windows ARM64 tuning was kept off Linux: applying the short-compare
changes here shifted unrelated code and regressed 1024-byte clone despite
keeping the same clone algorithm. After restoring the original Linux
paths, the linked Release text was byte-identical to the `6dc9e736`
control. The final 15 pinned pairs against frozen C passed every row,
with a slowest median/minimum ratio of 1.053/1.048 (1024-byte concat).

## Comparing two builds

To reproduce the comparison for the merged library collection switch, use
`0d85605` as the candidate and `7a1d748` (`Array`) or `939d210` (`Dict`) as the
builtin baseline. The harnesses measure both `-O0` and `-O2`.

A single timing on a shared machine measures the machine. Build the baseline and the changed
runtime in separate Release trees, then run the two executables **interleaved** (A, B, A, B, ...)
on one pinned core (`taskset -c 3` on Linux), at least 15 times each, and compare the minimum and the
median. Drift then hits both builds equally. The gate for a runtime change is "no regression outside
that noise", plus a stated limit on the growth of the hello-world executable at `-O2`.

For the concurrency fixtures, record the unchanged build with
`python benchmark/workloads/benchmark_concurrency.py measure --baseline-dir <baseline>
--repetitions 15 --report <baseline.json>`. After building the candidate in a different directory,
add `--candidate-dir <candidate>` to measure them interleaved, reversing A/B order on alternate
rounds. The report retains all samples, minima, medians, and executable sizes. Every execution must
produce the expected checksum with no stderr; a timing is not valid evidence if the work failed.
The concurrency gate uses a paired candidate/baseline median ratio and its deterministic
10000-resample 95% bootstrap interval. A lower bound above 1 is a regression outside sampled noise;
do not accept it merely because process startup or other work dominates the total. Keep builds,
validation, and adversarial executions idle while measuring. Retain the samples and increase the
repetition count for an inconclusive/noisy comparison.
