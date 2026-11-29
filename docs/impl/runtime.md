# Runtime Implementation

The runtime is declared in `lib/Runtime/include/joyeer/runtime.h`. It is written in Joyeer
(`lib/Runtime/core/`): UTF-8 validation, string equality and ordering, owned strings,
arrays, dictionaries, the native buffer helpers, `print` for every scalar,
`joyeer_panic`, the allocator with its leak counter, and the program entry. The
build-tree compiler compiles the core, entry logic, C `main`/`wmain` wrappers, thread primitives,
and channels as separate archive members. Windows ARM64 adds a private memory helper member.
All runtime members are written in Joyeer ([decision 0008](../decisions/0008-runtime-core-build-shape.md)). The
`JoyeerRuntime` static archive is linked into generated programs;
LLVM and LLD belong to the [compiler backend](backend.md), not the
program runtime. See [building](../building.md) for platform prerequisites.
The runtime is not offered as separately selectable `abi`, `core`, or `std`
profiles. Programs depend on the target's C runtime and startup/link inputs;
freestanding, kernel, embedded, and no-libc profiles are not supported.

The [standard modules](../../specs/12-modules.md#125-standard-modules)
are distinct from the runtime archive and use the [fern](fern.md) source-module workflow.
The [C binding implementation](c-interop.md) supports the restricted
by-value scalar runtime-source boundary of [§19](../../specs/19-c-interop.md).
It does not replace any production C algorithm or compiler-known runtime
interface described here.

It supplies checked `Int` add/subtract/multiply/divide/remainder, scalar/string printing,
string storage and operations, arrays and dictionaries, scalar and string
printing, panic and bounds traps, and the process entry and allocation-balance
check. File, filesystem, process and standard-stream operations are in the
`System` module instead (see Host operations below).
Generated Joyeer arithmetic uses inline LLVM checks, and array element access is a bounds-checked method of the
library `Array<T>` (`lib/Runtime/collections.joyeer`); the runtime has no checked-arithmetic or
array-indexing entry points of its own (the former ones were removed in runtime plan stage 0). The runtime does
provide the array ownership ABI (`joyeer_array_*_abi`) that the library type calls. String and dictionary
accesses use runtime operations. The LLVM emitter generates `joyeer_main`, which is not a dedicated C runtime
operation. String byte reads and `count`, concatenation, equality, ordering and `String.utf8()` are always-inlined
functions of the collections prelude ([0028](../decisions/0028-ir-opcode-set.md)); a byte read is an inline bounds
check and load, and the others call `joyeer_string_concat_abi`, `joyeer_string_equal_abi`,
`joyeer_string_compare_abi` and the owned-array creation API by their Int signatures.
String ordering normalizes a nonzero `memcmp` result to -1 or 1. Length
breaks ties when the common prefix is equal, including when it is empty.
On Windows ARM64, equality and ordering for an 8- to 16-byte range
compare two unaligned words covering the common prefix without reading past
either input.
Ordering byte-swaps the first unequal word to compare its bytes in order.
See the [macOS ARM64 comparison](../../tests/perf/README.md#r0-on-macos-arm64).
On Windows ARM64, concatenation interleaves 64-byte copies when both inputs
are 256 to 4096 bytes; the remaining bytes and other sizes use bulk copy.
The result still owns one tracked allocation. Other targets use bulk copy
for the entire concatenation.

Dictionary lookup and replacement share a linear scan. It checks the signed
last-entry address before reading any key, then advances by the nonnegative
stride; the Int-key path loads the search key once. Array byte offsets use
the compiler's checked signed multiply, and eight-byte appends use unaligned
load/store intrinsics instead of an out-of-line copy. These paths preserve
the public C ABI and the existing destruction callbacks. See the
[AArch64 comparison](../../tests/perf/README.md#collection-hot-path-follow-up).

The allocator computes the same small classes with a fixed shift per octave
instead of dividing by a variable stride. When Linux must move a growing
block into a dedicated mapping, it can first try reserving a 2 MiB span if
`RLIMIT_AS` is unlimited and allocator scratch storage is already available.
A 16-byte address offset distinguishes a successful reservation from a
normal mapping; the allocator
uses the original base and full span to resize or unmap it. If the reserve
does not fit, a page-rounded allocation is still tried. Linux can use
`mremap` for further growth, falling back to allocate/copy/free on failure.
No mapping is retained after destruction, and reallocation does not change
the live-block count. Other hosts still use page-rounded dedicated mappings.

The [contract functions](../../specs/09-contracts.md#92-standard-checks) are
ordinary bundled Joyeer functions. They pass a borrowed message to
`joyeer_panic_bytes` as a pointer and a byte count, so even embedded NUL or
non-UTF-8 bytes survive. The core panic path allocates nothing, makes a
best-effort output flush and diagnostic write, and exits without unwinding.
Compiler-generated traps still use the existing `joyeer_panic` C-string ABI.

Scalar printing includes all integer widths, `Float`, and `Double`. Signed
integers use the existing 64-bit printer after sign extension; unsigned
integers use an unsigned printer after zero extension. Floating printers use
9 and 17 significant decimal digits, respectively, written exactly like the C
library's `%.9g` and `%.17g` ([decision 0010](../decisions/0010-floating-point-printing.md)). These internal printing
adaptations do not introduce implicit conversions at explicit C bindings.

Checked `Int` division truncates toward zero; a nonzero remainder has the
dividend's sign. The generated checks
panic on a zero divisor or `INT64_MIN` with divisor `-1`, before evaluating
the C arithmetic operation. The generated LLVM checks have the same behavior
at every optimization level. Diagnostics distinguish `integer division by
zero`, `integer remainder by zero`, `integer division overflow`, and `integer
remainder overflow`.

## Runtime migration validation

The static archive contains only Joyeer-emitted objects (`RuntimeArchiveMembers`).
The per-object symbol gates check the exported `runtime.h`/`native.h` ABI
and allowed imports. The linked `System` gates check Win32-only own-entry
programs on Windows, glibc startup plus compiler support on Linux, and
libSystem without stdio on macOS. See [decision 0011](../decisions/0011-runtime-without-the-c-library.md)
for the allowed dependencies.

The native x86-64 Debug and Release [validator results](../decisions/0031-equatable.md#platform-validation)
are from Windows and Linux (WSL2) at `5d75dad`. The
[macOS ARM64 validation](fern.md#macos-arm64-toolchain-validation) records
the newer SDK and descriptor/no-stdio results.

Plan 0008 closed on 2026-11-28. The Windows ARM64 performance follow-up used
`6dc9e736` plus the target-scoped tuning and LLVM/LLD 22.1.8. The final
unfiltered `scripts/validate.py` runs on Windows 11 build 26730 (MSVC
14.52.37025) and Ubuntu 26.04.1/WSL2 passed without retries:

| Platform | Debug CTest | Release CTest | Root `fern test` per configuration |
|---|---:|---:|---:|
| Windows ARM64 | 2319/2319 | 2318/2318 | 7/7 |
| Linux AArch64 | 2297/2297 | 2296/2296 | 7/7 |

These runs included the archive and per-object symbol gates and the
platform's linked `System` import checks. The Windows run also covered own
entry and the ARM64 private memory helpers; Linux covered the AArch64
startup-import rejection fixtures.

The [R0 performance results](../../tests/perf/README.md#r0-on-windows-x64)
compare all twelve rows against the frozen C runtime at `-O2`, on the same
machine for each pair. All five platforms met the 10% limit without a
performance exception. A benchmark does not replace an unfiltered native
Debug and Release validation or certify another architecture.

## Threads

`lib/Runtime/core/threads.joyeer` is the fourth archive object (decision 0016): thread, mutex and
condition functions with the C ABI declared in `runtime.h` (`joyeer_thread_start_abi`,
`joyeer_thread_join_abi`, `joyeer_mutex_*_abi`, `joyeer_condition_*_abi`). Windows uses
`CreateThread`, `SRWLOCK` and `CONDITION_VARIABLE` from `kernel32`; Linux and macOS use `pthread`
through the C library the program already links. The caller supplies the storage (128 bytes for a
thread, 64 for a mutex or condition, all zeroed), so the functions never allocate. A thread runs a
`void entry(void *argument)` through a private trampoline with the platform's thread-routine
shape, with an explicit 8 MiB stack on every platform, and at most 256 threads may be unjoined at
once (`JOYEER_THREAD_LIMIT` beyond that). The rest of the runtime is thread safe from P4 on (next section).

The thread object is linked only into a program that references it. On Windows, forcing the
bundled C startup wrapper does not pull in the thread or channel objects. The tests are
`tests/unittests/runtime/thread_test.cpp` (start and join, many threads, visibility after join,
mutual exclusion, wait and wake, the thread limit, null arguments, and `static_assert`s that the
operating systems' lock types fit the storage) and the `RuntimeThreadsObjectSymbols` gate.

## Thread safety

Decision [0017](../decisions/0017-runtime-thread-safety.md). Every runtime function may be called
from any started thread. Locks are taken only while the count of unjoined threads (slot 11) is
non-zero, so a single-threaded program pays one load and one branch per lock site. The locks
(`core/locks.joyeer`) sleep: a futex mutex on Linux (built on the atomic compare-and-exchange and
exchange intrinsics), `SRWLOCK` on Windows, `os_unfair_lock` on macOS. The allocator has one lock
(slot 12); standard output (slot 13) and standard input (slot 14) have separate locks and state
blocks. A `print` is atomic. The first panic claims slot 38; later panics, and any thread that
reaches a lock afterwards, park, so the message appears once with status 1. Returning from `main`
with an unjoined thread is a runtime error. `RuntimeTestsThreadedMode` reruns the runtime suite with
a parked thread so every locked path executes.

## Static slots

Sixty-four eight-byte, zero-initialised words shared by every unit of a program
(`joyeer_intrinsic_static_slot`). The assignment, in one place:

| Slots | Owner | Use |
|---|---|---|
| 0 | allocator | the leak counter |
| 1 | allocator | the allocator state address |
| 2 | streams | the output state block |
| 3 to 7 | streams | output system-call scratch |
| 8 | streams | input system-call scratch |
| 9 | panic | panic scratch |
| 10 | | free |
| 11 | threads | the number of unjoined threads |
| 12 | allocator | the allocator lock |
| 13 | streams | the output lock |
| 14 | streams | the input lock |
| 15 | streams | the input state block |
| 16 | entry | the process environment block address |
| 17 to 31 | System | reserved for the `System` module |
| 32 to 33 | entry | string scratch |
| 34 to 36 | entry | the argument handle |
| 37 | entry | the byte buffer |
| 38 | panic | the panic flag |
| 39 to 63 | | free (tests use 40, 41, 60 and above) |

## Process entry and exit

Native executables require exactly one root-module entry: `func main()`
returning `Void` or `func main(args: [String]): Int` with a borrowing `args`
parameter. A single-file input is its own root module; dependency functions
named `main` remain ordinary functions and are not selected as entries. The compiler emits
C-callable `joyeer_main_uses_arguments` and `joyeer_main` wrappers; the latter
receives a pointer to runtime-owned argument storage and returns an `int64_t`
status (zero for parameterless `main`). No collection is passed by value
across the generated-module/runtime boundary. Missing and invalid entry
signatures produce compiler diagnostics, not platform linker errors.

The entry (`lib/Runtime/core/entry.joyeer`, Joyeer) omits the executable name and preserves argument boundaries,
empty arguments, and spaces. POSIX arguments preserve their original bytes.
Windows converts UTF-16 arguments to UTF-8, rejecting invalid
encoding. A Windows program that calls no C library starts at `joyeer_start`, which splits
`GetCommandLineW` by the C runtime's rules and never initialises the C runtime; one that does,
or that links a native library, keeps the C startup and `wmain` (the linker reads the program
object's undefined symbols to decide, [decision 0011](../decisions/0011-runtime-without-the-c-library.md)).
On Windows ARM64 the own-entry link resolves `memcpy`, `memmove`, `memset`, and `memcmp` through
private Joyeer wrappers over kernel32. The static ARM64 VCRuntime versions can depend on CRT
initialization; the C-startup link still uses those standard CRT routines.
The runtime owns the array until the Joyeer function has returned
and cleaned its local values and temporaries. It then destroys the argument
storage and checks the runtime-managed allocation balance. Leaks fail the
process; otherwise an exit status in `0..255` is returned. An out-of-range
`Int` is reported as a runtime error and fails instead of being truncated.

## Value storage and ownership

String concatenation, equality, ordering, byte indexing, deep cloning, and
destruction use runtime storage. See the [string implementation](string.md)
for byte representation, UTF-8 limitations, and value semantics. The
prelude's `byteToInt(value:)` zero-extends `UInt8` to signed 64-bit `Int`;
`byteToString(value:)` creates an owned byte using
`joyeer_byte_to_string_abi`, so normal cleanup applies.

The runtime allocates through `joyeer_alloc`, `joyeer_realloc` and `joyeer_free`
(Joyeer, `allocator.joyeer`), a size-class allocator over `VirtualAlloc` / `mmap` that keeps the leak counter
(decision [0011](../decisions/0011-runtime-without-the-c-library.md)). Collection allocations retain element
layout and clone/destroy callbacks. On the current 64-bit layout, private
headers occupy 24 bytes for arrays and 72 bytes for dictionaries, before
payload and allocator overhead. These callbacks can introduce indirect
calls without source-level protocol dispatch. Allocation/free updates a
atomic balance counter; this is accounting, not reference counting or
synchronization of other state. Windows ARM64 uses relaxed updates and a
sequentially consistent snapshot load; other targets keep sequentially
consistent adds ([decision 0017](../decisions/0017-runtime-thread-safety.md#the-counter)).

Joyeer IR `copy`, `take`, and `destroy` operations lower to generated per-type
LLVM helpers, which recurse through structs and tagged payloads and call
runtime string/collection operations. Scope lowering destroys owned storage
and temporaries in reverse order on normal and early-return paths. The
Joyeer entry checks the allocation count after the generated function returns and
its borrowed argument storage is destroyed, making integration-test leaks
observable. The balance covers runtime-managed storage, not arbitrary future
unsafe/native allocations; zero outstanding allocations does not mean the
program was allocation-free.

### Collections

Arrays provide construction, checked indexing, mutable element projection,
ownership-transferring append/growth, recursive clone, and reverse-order
element destruction in `lib/Runtime/collections.joyeer`.
`&values.append(element: value)` requires an addressable mutable `Array<T>`.
`values.removeLast()` calls `joyeer_array_remove_last_abi`, which moves the last element's bytes into the
result payload and shortens the array without destroying the element.
`consume values.consumeEmpty()` calls `joyeer_array_consume_empty_abi`, which traps (`array not empty`)
unless the count is zero and otherwise frees the storage and zeroes the handle.
The library transfers a type-correct `T` through a typed stack slot to `joyeer_array_append_owned_abi`;
the runtime grows geometrically and retains element clone/destroy callbacks.
Borrowed heap-backed elements are cloned before transfer; owned temporaries
move directly into the array.

The legacy C array callbacks clone in forward order and destroy in reverse.
Their normal walks check bounds before walking the stride; zero-sized elements
still skip cloning and call the destroy callback once per live element.

The library `deinit` destroys the live range last to first, preserving the linear range guard before any
zero-address return. A live handle then clears its count and invokes `joyeer_array_destroy_abi` to free
exactly the original block. Literal and clone output use typed raw stack slots, moved out without creating
extra owning zero-output locals. The C imports use the runtime's scalar
address ABI (`Int`), avoiding a second LLVM pointer-typed declaration of those same functions.
The compiler retains role-keyed constant-block encoding, native byte/string-array marshalling, syntax/display
binding, and the collection capability checks; it does not dispatch array methods by their public names.
`String.utf8()` calls the array's `string_utf8` role method on an inert zero `[UInt8]`.

Dictionary lookup is linear, not hashed. Dictionaries provide construction,
count, primitive/string-key lookup, mutable insert/update growth, recursive
key/value clone, and destruction. Mutable `&dictionary[key] = value` lowers
to `joyeer_dictionary_set_owned_abi`. Missing keys take both key and value.
Existing keys retain their original key storage, destroy the incoming
duplicate key and previous value, and take the replacement value without
changing `count`.

`Dict.get(key:)` uses nontrapping `joyeer_dictionary_find_abi`: a borrowed
value address indicates a present key, and null indicates absence. Invalid
handles or key types still trap. This private pointer never escapes to Joyeer
source. The library's `dict_get` constructs `Optional<V>` and clones the present value
with `clone_at`; neither the receiver nor an absent
payload is cloned. Zero-sized values have a non-null presence address but
require no payload load. Strict `joyeer_dictionary_at_abi` retains its
missing-key trap and shares the single-pass lookup.

Construction uses the same replacement policy: equal keys retain the first
key storage and the last supplied value, and `count` includes only unique
keys. Construction compacts entries in place and destroys discarded keys
and replaced values exactly once. Cloning a normalized dictionary preserves
its count and independently clones its entries without repeating duplicate
key detection.

### Collection validation

The [library collection switch](https://github.com/joyeer/joyeer-lang/pull/31)
removed the dedicated `Array` and `Dict` type kinds and executable opcodes.
Full [platform validation](../building.md#full-platform-validation) passed
with LLVM 22.1.8:

| Platform | Revision | Debug and Release (each) |
|---|---|---|
| Windows x64 | `a14b5f2` | CTest 2005/2005, `fern test` 7/7; selected CTest cases passed on rerun |
| Linux x86_64 (WSL2 Ubuntu) | `a14b5f2` | CTest 1981/1981, `fern test` 7/7; no reruns |
| macOS ARM64 | `799dce4` | CTest 2019/2019, `fern test` 7/7; no reruns |

The native macOS run used SDK and deployment target 26.5. An independent `Dict`
pass at the same revision passed nine runtime checks (including two expected
missing-key traps) and ten expected compiler rejections at each of `-O0` and
`-O2`. The cases covered literal evaluation and destruction order, nested
mutation and copying, lookup, and key and value constraints.

On 2026-11-22, the maintainer confirmed completing the remaining Windows x64
and WSL verification and approved retiring the plan after the macOS pass.
The table records the functional runs, not benchmark timings. The benchmark
method and revisions are in [Comparing two builds](../../tests/perf/README.md#comparing-two-builds).

### Unit values

Source `Void` values use LLVM's zero-sized `{}` type in value and storage
positions. Ordinary `Void` functions still return LLVM `void`; the separate
C-callable `joyeer_main(ptr)` wrapper returns `i64`, including zero for a
parameterless source `main()`. Unit constants require no instructions; unit
loads, stores, takes, and enum payload reads/writes need no data access.
Logical storage and full-debug metadata still describe unit bindings.

`Result<Void, E>` retains the ordinary enum tag and error storage. Tag-directed
ownership helpers clean an active nontrivial error payload but not a unit
success payload. Arrays and dictionaries can store zero-sized unit values
while retaining their metadata, allocation, count, and bounds behavior. No
new runtime allocation or destruction API is introduced for unit values.

## Host operations

The portable filesystem, processes, streams, environment lookup, and clocks
are ordinary Joyeer functions in the `System` standard module
([spec §18](../../specs/18-host.md)). A program writes `import System`.
Host functions are not builtins. The original host error and status
enumerations (`IOError`, `FileSystemError`, `FileKind`,
`ProcessStatus`, `ProcessError`, `StderrError`, `StdinError`) remain prelude
types, so user code and `System` share one definition.

`System` reaches the operating system through `@c_extern` bindings, authorized
by the module's `native-bindings = true` ([§19](../../specs/19-c-interop.md)): the
Win32 API on Windows, the kernel on Linux and libSystem on macOS, selected per function by
`@platform`.
Per-platform files hold the primitives and one portable file holds the logic;
see [decision 0003](../decisions/0003-pure-joyeer-filesystem.md),
[0006](../decisions/0006-runprocess-in-joyeer.md) and
[0007](../decisions/0007-stdio-in-joyeer.md). Paths are validated for UTF-8, an
embedded NUL and emptiness before the host is asked, and become UTF-16 on
Windows and UTF-8 on POSIX. Contents are never validated and remain arbitrary
bytes.

Owned file and directory APIs use `deinit` to release their native tokens.
Windows uses non-inheritable handles; Linux and macOS use close-on-exec file
descriptors. macOS uses the fixed-signature `openx_np` to avoid variadic
`open` and set close-on-exec atomically; exclusive creation applies the process
umask to mode `0666`. `opendir` supplies a close-on-exec directory stream.
`replaceFile` publishes a closed file with `MoveFileExW`, `renameat`, or
`rename`, without a cross-filesystem copy fallback. It does not flush data
or metadata or coordinate competing lockfile writers.
The separate [anchored operations](../../specs/18-host.md#anchored-output-operations-provisional)
on Linux and macOS coordinate cooperating tools and flush both staged data
and containing directories. Darwin uses local APFS anchors, the runtime-only
fixed-mode `openat` binding, `renameatx_np`, and `F_FULLFSYNC`. The native fixture
checks the Darwin `stat` and `statfs` fields read by these operations.
Directory enumeration uses the same cursor for the owned API and
`listDirectory`. [Process owners](../../specs/18-host.md#183-child-processes)
are created by the same launcher as `runProcess`; the scoped owner consumes
and reaps the child on explicit wait or on normal destruction.

Host queries live in `lib/System/queries*.joyeer`. Windows uses wide
environment, directory, and process-image APIs, `GetTickCount64`, and
`FILETIME`. Linux uses raw calls (including `/proc/self/exe`) and the inherited
environment vector, not libc. macOS queries the current process image with
`proc_pidpath`. See the [validation record](supported-features.md#standard-library-validation).

What the runtime still provides to them:

| Symbol | Purpose |
|---|---|
| `joyeer_stderr_write`, `joyeer_stdout_flush`, `joyeer_stdin_read_byte`, `joyeer_stdin_discard` | The standard streams, written straight over the operating system (`streams.joyeer`) |
| `joyeer_string_clone_abi` and the array API | Construct owned `String` and `[String]` results |
| `joyeer_host_valid_utf8` | Strict UTF-8 validation, shared with the Compression native unit |

Results use the ordinary tracked runtime allocation and recursive destruction.
Failures carry the original platform code; categories are mapped to the enum
cases in Joyeer. `readStdinLine` holds at most `maximumBytes + 1` bytes of a
line, flushes standard output before it blocks, and reads bytes exactly (no
text-mode translation, as nothing translates). `writeStderr` writes exactly its
bytes without a trailing newline, at once. Both use the runtime's own streams, which
talk to the operating system directly (decision
[0011](../decisions/0011-runtime-without-the-c-library.md)), so no C library buffer,
mode or `errno` is involved; failures carry errno-style codes (9, 13, 28, 32, 5). On Windows
the whole of `System` now calls only `kernel32`, including the legacy narrow-path
`readFile` (`CreateFileA`, with the C library's mapping of system errors to `errno`
codes). On Linux the file, directory and process operations are system calls
(`filesystem_linux.joyeer`, `process_linux.joyeer`); macOS calls libSystem.

The macOS file primitives retry `openx_np`, `read`, and `write` on `EINTR`
and return short successful transfers as progress. They close each descriptor
once and capture `errno` before cleanup. The
[native fixture](../../tests/lib/System/macos-fixture.c) checks the filesystem
and spawn layouts against the SDK headers and injects `EINTR` before and after
short transfers and before `waitpid` succeeds. The native descriptor and Mach-O
no-stdio checks passed at `-O0` and `-O2` in Debug and Release in the
[repaired macOS ARM64 working tree](fern.md#macos-arm64-toolchain-validation).

The end-to-end filesystem and process cases passed on Windows ARM64 and Linux
AArch64 (WSL2) in both Debug and Release, compiling the fixtures at `-O0`,
`-O2`, and with full debug information. The child saw the exact inherited
value, including its space and `=`. The assertions distinguish an absent file
from an absent parent (Windows codes 2 and 3, Linux `ENOENT` 2 for both),
preserve the directory-read and exclusive-create error codes, and distinguish
an absent executable from a non-directory working path.

### Linux filesystem layout

On 2026-11-28, Clang 22.1.8 compiled layout assertions for both
`x86_64-linux-gnu` and `aarch64-linux-gnu` against the installed Linux UAPI
`linux/stat.h` and the upstream
[`linux/dirent.h` from v6.18](https://github.com/torvalds/linux/blob/v6.18/include/linux/dirent.h).
`struct statx` is 256 bytes with a two-byte `stx_mode` at offset 28;
`struct linux_dirent64` has a two-byte `d_reclen` at offset 16 and `d_name`
starts at offset 19. These are the offsets `filesystem_linux.joyeer` uses.
The assertions check both target layouts; native `System` tests on AArch64
under WSL2 separately exercised both syscalls.

### Reader allocation costs

The [prefix limit](../../specs/18-host.md#182-filesystem-operations) bounds
the bytes accepted, not the exact allocation capacity. `readFilePrefix` uses
at most 64 KiB of read scratch, reduced for smaller limits and omitted for a
zero limit. It accumulates the accepted bytes in an array and copies them
into an owned `String`. `readStdinLine` uses a separate buffered input path
and also copies its accumulated line into an owned `String`.

A macOS ARM64 `-O2` comparison used the C readers at `4f4a469` and the
Joyeer readers based on `8289622` with the scratch limit above. Hooks around
allocation calls recorded the peak sum of live requested bytes (including
path conversion) and bytes copied by string-clone calls during each read.
These figures exclude host buffering, allocator rounding, and transient
storage inside a resize; they are not RSS measurements.

| Read | C peak bytes | Joyeer peak bytes | String-clone bytes, C to Joyeer |
|---|---:|---:|---:|
| Zero-byte prefix | 10 | 88 | 0 to 0 |
| 16-byte prefix | 16 | 138 | 0 to 32 |
| 65,537-byte prefix | 65,537 | 262,204 | 0 to 131,074 |
| 65,537-byte whole file | 196,609 | 262,204 | 65,537 to 131,074 |
| 16-byte stdin line | 33 | 72 | 16 to 32 |
| 65,537-byte stdin line | 131,075 | 262,170 | 65,537 to 131,074 |

The 65,537-byte prefix had identical allocation results on files of 65,537
bytes and 8 MiB with the same prefix: 2 new allocations and 6 resize
requests in C, versus 9 new allocations and 32 resize requests in Joyeer.
Capping the scratch size reduced the Joyeer peak from 131,178 bytes to 88
for a zero limit and to 138 for a 16-byte limit.

## Limits and validation

The native pipeline supports compiler-known heap-backed values and recursive
aggregates; user-defined `deinit`, noncopyable user types, and explicit copy
initializers are not implemented. `print` supports primitives and strings,
not arbitrary aggregates. File input is synchronous, with whole-file reads and
the bounded `readFilePrefix` interface; streaming is not available. Portable
writing is create-new only; classification
does not expose general metadata. Replacement, recursive cleanup, process
capture, timeouts, and asynchronous handles remain outside this interface.
See the
[backend limitations](backend.md#5-known-limitations) and
[IR verification bounds](ir.md#5-verification) for other gaps.

Panic writes any buffered standard output, then its message to standard error, directly
through the system interface (`WriteFile`, the Linux `write` system call, libSystem), and ends the
process with `ExitProcess`, `exit_group` or `_exit` and status 1, avoiding platform crash dialogs
while remaining unrecoverable. `print` and a panic share one standard output buffer
([decision 0011](../decisions/0011-runtime-without-the-c-library.md)).


Focused test labels include `runtime`, `e2e`, `native`, `file-io`, `filesystem`,
`process`, `stdin` and `host`.
End-to-end tests verify string/collection ownership, runtime traps, argument
boundaries, return statuses, and zero final allocation balance. Entry tests
cover both `main` forms, empty and spaced arguments, Unicode arguments,
POSIX raw bytes, normal and out-of-range statuses, and missing, duplicate,
or invalid signatures. Windows-only entry tests reject unpaired high and low
UTF-16 surrogates and verify supplementary Unicode conversion and cleanup.
The 15 POSIX `E2EEntry*` cases no longer depend on Clang driver discovery.
The [native executable test helper](../../scripts/cmake/verifyNativeExecutable.cmake)
captures Joyeer compiler and program output with explicit UTF-8 encoding.
On Windows this avoids CMake's policy-dependent `AUTO` decoding through the
console code page; it does not change the program's output bytes or the
console code page.

The host operations are tested through the language. `SystemTests`
([tests/lib/System](../../tests/lib/System)) runs under `fern test` and
states the expected result of each scenario, rendered by error case rather than
platform code, with the Windows and POSIX values or alternatives where the
platforms genuinely differ. It covers Unicode and malformed paths, create-new
preservation, classification and enumeration, empty-directory removal, argument
quoting, completion statuses, standard-error bytes and mode restoration, line
splitting and limits, the stdout flush before a read, and closed descriptors.
End-to-end fixtures (`tests/e2e/filesystem.joyeer`, `process.joyeer`,
`read_file.joyeer`, `stdin_lines.joyeer`) and the module fixtures under
`tests/modules/host_*` exercise concrete result types, early propagation, owned
outputs, unit successes, optimization levels and full debug emission. Compiler
unit tests check that the host enumerations are prelude types and that no host
function is.
On POSIX, `Fern.HostFailures` distinguishes `ENOEXEC` for an executable file
in an invalid format from `EACCES` for a file without execute permission. It
also checks that a signaled program or compiler is reported as such, rather
than as an ordinary nonzero exit.
Many end-to-end tests are registered only when `JOYEER_CLANG_EXECUTABLE`
was found during CMake configuration; see
[backend validation](backend.md#6-validation) before treating a label
run as the complete acceptance suite.

`GeneratedOwnership` generates programs that exercise moves, loops,
branches, early returns, and `?` at `-O0` and `-O2`. It checks program output
and the allocation-balance check on normal exit; this does not replace
[ASan checks for the generated runtime core](../building.md#full-platform-validation).

`E2EExecutableStdinLinesO0`/`O2` feed standard input to a compiled program.
Moss's `Moss.Serve` test and the live-pipe check in
[the serve contract](../../tools/moss/docs/jvm.md#persistent-session-moss-serve)
depend on `readStdinLine` flushing standard output before it blocks.

On 2026-11-28, `4e2c2cad` plus the test audit changes were validated on a
native Apple M3 Pro with macOS SDK 26.5 and LLVM/LLD 22.1.8. The unfiltered
validator passed 2293/2293 CTests in Debug and 2292/2292 in Release, with
7/7 `fern test` targets in each. A separate Debug build without the optional
Clang driver passed all 15 entry cases and `Fern.HostFailures`; separate
sanitizer builds passed all six runtime ASan cases at `-O0` and `-O2`.

The historical [Linux x86-64 results](../decisions/0031-equatable.md#platform-validation)
record aggregate CTest counts, not whether the formerly conditional entry
cases ran. The audit did not recover case-level logs or rerun that platform.
The next native x86-64 validation should record the registered tests and
per-case results.

## Channels

The public generic ends and their methods are declared in `lib/Runtime/concurrency.joyeer`,
bundled into the compiler's source prelude ([0023](../decisions/0023-library-concurrency.md)).
The ends are ordinary `deinit` structs, including the hidden live flag; the ABI handle remains a private
`Int`. Creation uses raw `Int` output slots and then constructs both ends. Sending/receiving use
typed stack slots, not message allocations. A failed send destroys its unsent value, and the
destruction query leaves the callback null for trivial element types.

`Optional` and `Result` live in a second bundled prelude, `lib/Runtime/roles.joyeer`, which is always
loaded and is not replaced by a caller-supplied prelude
([0024](../decisions/0024-library-optional-and-result.md)). It is not a runtime unit (it may declare no C bindings), but its
declarations may use the layout intrinsics, and are verified as runtime code, including the four collection capabilities of
[0025](../decisions/0025-library-collection-capabilities.md) (`clone_at`, `destroy_range`, `clone_callback`,
`destroy_callback`; the last two lower to `type_helper`). A third independent runtime-authorized prelude, `lib/Runtime/collections.joyeer`,
provides `Array` and its calls to the existing runtime algorithms.

`lib/Runtime/core/channels.joyeer` is the fifth archive object (decision [0019](../decisions/0019-channels.md),
spec §21.9), linked only into a program that creates a channel (which also links the thread object and
`-lpthread`). One allocation holds the channel block: a mutex, two conditions, the capacity, stride, head,
count, element destroy callback, a closed flag per end and the ring buffer; the receiver handle is the block
address plus one. Everything, including the "last closer frees the block" decision, happens under the mutex;
closing the receiver moves queued values into a private buffer while holding it and destroys them after
unlocking. A wait with no unjoined thread (static slot 11
zero) traps as `channel deadlock`. The tests are `tests/unittests/runtime/channel_test.cpp`.
`waitForChannel` registers an optional waiter in each channel block only if none is ready. A send
or sender close latches the waiter's condition predicate while holding the channel lock; the waiter
never holds its mutex while taking a channel lock. It detaches every registration before releasing
its storage.

## Tasks

A task (decision [0018](../decisions/0018-tasks.md), spec §21) is one heap block from `joyeer_alloc`:
a zeroed 128-byte thread record (`JOYEER_THREAD_BYTES`), the block's own size, the aligned result,
typed target function, and aligned input. A specialized source-library entry moves the input out,
calls the typed function value and stores the result; `joyeer_thread_start_abi` runs it, and the
source `join` calls `joyeer_thread_join_abi`, moves the result
out and frees the block with the stored size. A refused thread traps with `too many tasks` or `cannot
start task`. Because the block is ordinary allocator memory, the leak counter needs no task rule, and
the private task-block owner's `deinit` traps (`task dropped without join`) if one is ever dropped
live. `join` consumes that owner field and clears its address after freeing the block. Linux links
`-lpthread` after the runtime archive group when emitted source functions reference the thread/channel
ABI, including destruction paths. No concurrency type kind, opcode, or backend task thunk remains.

## Concurrency validation

The [final platform validator](../decisions/0023-library-concurrency.md#final-platform-validation)
covered tasks, channels, thread safety, and idle-worker dispatch on Windows
ARM64, macOS ARM64, and WSL2 AArch64. The new Linux run also exercised bounded
connect and send, capped poll, and the one-shot read queue through the real
`System` library. Its [glibc 2.31 link check](../decisions/0016-thread-primitives.md#gating-and-the-link)
verified that task and channel programs need `-lpthread` on older glibc.
