# Compiler Backend Implementation

> **Status:** The supported language surface builds LLVM IR objects inside
> the platform backend library, which verifies them, generates machine code, and links
> native executables with in-process LLVM/LLD on Windows, macOS, and Linux.
> The current implementation covers the native acceptance workload and
> regression cases for conditional evaluation, ownership flow, guarded
> payloads, and loop storage. Verifier, native ABI, and library gaps remain.
> A struct `deinit` is implemented (decision 0015); explicit copy initializers are outside
> the [implemented language surface](supported-features.md).

For the runtime and process startup, see [Runtime](runtime.md).

---

## 1. Pipeline

The compiler pipeline is:

```text
source
  -> lexer / parser
  -> name resolution
  -> type checking
  -> control-flow semantic analysis
  -> verified Joyeer IR
  -> versioned C ABI carrying Joyeer IR bytes
  -> LLVM context / module / types / instructions / debug metadata
  -> LLVM optimization and .o / .obj generation
  -> LLD + JoyeerRuntime
  -> native executable
```

The compiler-side emitter lives in `compiler/codegen/llvm.h` and
`compiler/codegen/llvm.cpp`. It verifies Joyeer IR, encodes it into a private byte
format, and calls the backend's versioned C ABI. This is an in-memory call,
not a source file or a persistent object format. The backend decodes its own
Joyeer model and uses LLVM `IRBuilder` and `DIBuilder` to construct objects;
it does not construct or parse LLVM assembly in the normal compilation path.

The backend returns an opaque module handle. LLVM owns the types, constants,
functions, basic blocks, instructions, and metadata in that module's context.
The compiler owns only a `shared_ptr` control block whose deleter calls the
backend's C destructor. No LLVM C++ type, STL allocation, or exception crosses
the ABI. The context outlives its module; the lowering session and decoded
Joyeer model are discarded once construction finishes. Operations on the same
handle are serial; independent handles have independent contexts.

For inspection, `--emit-llvm` calls LLVM's module printer. Native executable and internal runtime-object
builds skip that serialization and retain the module handle through object
generation. Executable linking receives a COFF, Mach-O, or ELF object and the runtime
archive, never Joyeer source or an LLVM `.ll` source file. Object generation
clones the portable module before setting a native target/data layout and
optimizing it, so inspection and repeated generation do not change the original.
The clone converts legacy debug intrinsics to LLVM debug records before
optimization and code generation. The portable module keeps its textual
`llvm.dbg.declare` representation for inspection; native compilation does not
depend on a print/parse round trip to normalize debug information.

### Lowering responsibilities

Implementation files are grouped by ownership under `compiler/codegen/`
and `compiler/backend/`:

| File | Responsibility |
|---|---|
| [llvm.cpp](../../compiler/codegen/llvm.cpp) | Compiler-side verification, byte transport, diagnostic copying, and opaque-handle ownership |
| [ir_wire.h](../../compiler/backend/ir_wire.h) | Shared field visitors and bounded decoding of private Joyeer IR bytes |
| [native_module.cpp](../../compiler/backend/native_module.cpp) | C ABI construction, printing, destruction, and exception translation |
| [native_module.h](../../compiler/backend/native_module.h) | Backend-only context/module storage and opaque handle definition |
| [native_ir.h](../../compiler/backend/native_ir.h) | One lowering session's state, caches, and responsibility declarations |
| [native_types.cpp](../../compiler/backend/native_types.cpp) | Construction sequence, type/layout mapping, runtime declarations, globals, and stack utilities. For each dictionary entry structure it asserts that the target layout places the value at `alignTo(size_of<K>, align_of<V>)` within the runtime's entry size, the formula the library passes the runtime ([0027](../decisions/0027-library-dict.md)) |
| [native_ownership.cpp](../../compiler/backend/native_ownership.cpp) | Type-specific clone/destroy helpers and active-payload ownership; destruction calls `deinit` when live, unconditionally for an inert-zero role struct. The `String` helper tests `data` inline and calls the runtime only when it is not null: every allocating producer stores a non-null block, and the zero value (moved-from, zero-initialized, or an unassigned native output) owns nothing, so dropping a moved-from `String` costs no call. Artificial helper subprograms and unknown-line implicit call locations preserve debug scopes while permitting inlining. Helpers inherit the referenced closed wrapper's `alwaysInline` policy |
| [native_functions.cpp](../../compiler/backend/native_functions.cpp) | Functions, instructions, checked arithmetic, patterns, and runtime entry adapters |
| [native_collections.cpp](../../compiler/backend/native_collections.cpp) | Role-array constant blocks and constant values. String operations are calls to the collections prelude ([0028](../decisions/0028-ir-opcode-set.md)), whose String projections `joyeer_intrinsic_string_data` and `_count` lower in `native_host.cpp` |
| [native_host.cpp](../../compiler/backend/native_host.cpp) | External builtins (`print`, byte conversions), native-binding calls, and the memory intrinsics |
| [native_debug.cpp](../../compiler/backend/native_debug.cpp) | DIBuilder types, scopes, variables, source files, and instruction locations |
| [backend.cpp](../../compiler/backend/backend.cpp) | Target-specific optimization/object generation and embedded LLD drivers |
| [linker.cpp](../../compiler/codegen/linker.cpp) | Artifact paths, runtime/SDK inputs, native linking, and debug sidecars |

Start with `Emitter::emit`, follow `joyeer_backend_build_module` into
`Builder::build`, and then read `emitFunction` / `emitInstruction`. Ownership,
collection, host, and debug helpers are separate implementation units of the
same session, not alternate execution pipelines. Functions are declared before
their bodies so forward calls and recursion work. Blocks are emitted in CFG
reverse postorder to establish dominating SSA values independent of storage
order. All stack allocations live in a one-time prologue; initialization and
debug declarations remain at their original execution sites.

Each lowering session indexes source functions, debug scopes, and debug
variables by their IR identities rather than scanning module-wide lists for
each call or source location. Destruction requirements reuse one
`ir::DestructionAnalysis` snapshot for the module's type graph. These indexes
and caches belong to that session, never to global state or another module;
sparse IDs and reordered definitions remain valid.

During unreleased development, the backend ABI version remains 1 even when
interfaces change. This is not a backward-compatibility promise between
development revisions: rebuild and deploy the compiler and backend together
from the same revision. The interface includes module construction, printing,
destruction, and the object options' module handle. The private IR wire version
is version 29. Numeric fields use 64-bit little-endian encoding; strings are
length-prefixed arbitrary bytes.
Inputs and callback messages are borrowed only during a call. Callbacks must
not throw, and clients must never delete or interpret the opaque handle.

The component is named `JoyeerBackend`. Its C header uses `JoyeerBackend*`
types, `JOYEER_BACKEND_*` constants/macros, and `joyeer_backend_*` entry
points. The shared library remains `joyeer-backend` with the platform's
usual prefix/suffix; rebuild compiler clients and the backend together.

### Source and build boundaries
Headers and implementation files are colocated under the top-level `compiler/`
and `lib/` directories; there is no separate public-header tree or installed
C++ SDK. `compiler/` contains the driver, frontend, diagnostics, Joyeer IR, and
backend-call adapters. These build as one private `JoyeerCompilerCore` object
target, reused by `joyeer` and the stage-specific C++ unit tests. Only
`main.cpp` belongs exclusively to the compiler executable. Include paths are
target-scoped: same-directory headers use their filename, compiler headers use
paths relative to the repository root (`compiler/...`, `lib/...`), and the
runtime C ABI headers are included as `joyeer/runtime.h` and `joyeer/native.h`.

`compiler/backend/` remains the shared `JoyeerBackend` C ABI library. Its LLVM
dependencies, exception handling, allocation, and Windows `/MT` compilation
are separate from the compiler core. The IR verifier (`compiler/ir/verifier.cpp`,
`compiler/ir/verifier/`, and the IR sources it needs, listed once as
`JOYEER_IR_VERIFIER_SOURCES` in `compiler/CMakeLists.txt`)
is compiled privately into this target with its own CRT and hidden visibility;
it is the same implementation, not a second verifier or a reused frontend
object file. `lib/Runtime/` builds the `JoyeerRuntime` static archive
linked into generated programs. Existing artifact names and install components
remain unchanged, and the private object target is not installed.

The layout permits a future Joyeer-written frontend/driver to use the same C
backend boundary. It does not implement self-hosting. The separate
[restricted C binding implementation](c-interop.md) supports runtime-only scalar
source imports/exports, not general user FFI.

For module compilation, one verified Joyeer IR module contains the reachable
graph of named explicit source-file sets. This whole-graph code-generation
container does not merge logical modules or their visibility boundaries, and
does not imply separately linkable library artifacts or a library ABI.
LLVM function linkage uses `joyeer_fn_<FunctionId>`;
aggregate types and ownership helpers likewise use numeric type IDs rather
than source names. Equal names in different modules or file-private scopes
therefore do not collide, and source declarations are not renamed to enforce
entry-point rules.

The native linker lives in `compiler/codegen/linker.h` and
`compiler/codegen/linker.cpp`. It calls the versioned C ABI in
`compiler/backend/backend.h` on every platform. The
native-backend library verifies the constructed module, runs the selected LLVM
optimization pipeline, emits a COFF, Mach-O, or ELF object, and invokes the
corresponding LLD driver in-process. A backend built with `JOYEER_BACKEND_TEST_HOOKS`
(the Debug presets and `validate.py`; off by default and in the Release presets, so
packages never carry it) verifies the module again after the pipeline, debug info
included, so an inlining that leaves a location outside its function's subprogram
fails the compile with `JOYEER_BACKEND_CODE_GENERATION_FAILED`
([0027](../decisions/0027-library-dict.md), closing 0026's known gap (a));
`E2EOptimizedDebugInfoIsVerified`, registered only with that option, proves the check
runs through a test-only fault injection (`JOYEER_BACKEND_TEST_CORRUPT_DEBUG_INFO=1`).
A mutex serializes LLD because its library
entry point has global process state. LLVM/LLD remain private backend
dependencies; the compiler never launches Clang or an LLD executable for
native output.

Native linking exclusively claims a process-identified temporary directory
for its object and, on macOS, its dsymutil log. A timestamp alone is not a
cross-process identity. Success and returning failure paths remove only
that claimed directory and report cleanup errors; concurrent compiler
processes cannot overwrite or remove one another's intermediate objects.

The C object-emission API still accepts textual LLVM IR when no module handle
is supplied, for standalone tests and explicit IR tooling. Only this fallback
uses LLVM's assembly parser; it is not the compiler's native build path.

The compiler passes the runtime archive from its own `lib/` directory to the
backend: `lib/JoyeerRuntime.lib` on Windows and `lib/libJoyeerRuntime.a` on
macOS and Linux. `--sysroot` changes standard-module lookup, not this archive.
On Windows, the backend DLL stays next to `joyeer.exe` and discovers MSVC,
Universal CRT, and Windows SDK libraries through LLVM's Visual Studio Setup
Configuration and registry helpers.
Before removing old executable or PDB outputs, the compiler uses the
backend's COFF library-path callback to check for aliases of known libraries
under those SDK and `LIB` search directories, and passes those paths to LLD.
It does not accept additional LLD command-line arguments from `LINK` or
`_LINK_`. This is output protection, not a receipt of actual linker reads.
The Windows SDK must supply `ntdll.lib` and `advapi32.lib` for System's
anchored NTFS operations.

Windows supports native x64 and ARM64 builds. The compiled backend architecture
selects the MSVC/UCRT/Windows SDK library directories and the COFF machine
argument. Object emission rejects an LLVM default target that disagrees with
the backend architecture. CMake selects the matching DIA SDK library and
checks the LLVM SDK's native architecture. This is native compilation, not an
architecture-switching or cross-compilation API; the versioned C ABI is
still restricted to native compilation.

Windows console executables embed a manifest with
`requestedExecutionLevel="asInvoker"` and `uiAccess="false"`. This disables
installer-name elevation heuristics for valid output names such as `setup`,
`install`, or `update`; generated programs run with their caller's permissions,
not through an elevation prompt. It is not a sandbox.

On macOS, CMake resolves the active SDK path and version with `xcrun`. The
backend passes them to the embedded Mach-O LLD driver together with the host
architecture and `libSystem`. Debug builds run the system `dsymutil` only to
materialize a sibling dSYM after code generation and linking are complete.
More precisely, this occurs whenever `-g` enables line tables, regardless of
the compiler optimization level; ordinary native output has no tool
subprocess. On Linux, the private Clang Driver library discovers the host ABI
inputs and returns an ELF linker command that embedded LLD executes without
spawning a process. On Linux and macOS, the backend honors the SDK's shared
LLVM setting so its LLVM code and the Clang/LLD libraries use the same LLVM
instance. See [Building Joyeer](../building.md) for SDK requirements.

The runtime archive is loaded lazily. The Windows C-startup link uses `/INCLUDE` on
`joyeer_runtime_crt_startup_anchor` to force the bundled `wmain` wrapper's archive member, without
forcing unrelated members or letting another `wmain` replace it. The Windows own-entry link still
starts at `joyeer_start`. Shared static slots use a coalesced `linkonce_odr` symbol; only
ELF/COFF attach COMDAT metadata because Mach-O does not support COMDAT.

Generated ownership helpers and authorized runtime wrappers have internal linkage. Closed literal, copy,
destruction and owned-element wrappers carry the verified `alwaysInline` policy, so their extra frames disappear
at O0 as well as O2. Every debug-enabled ownership helper has an artificial line-0 `DISubprogram`;
otherwise-unlocated implicit helper calls use unknown line 0, never a fictitious user location.
This replaces the earlier `NoInline` workaround without losing valid inline scopes.

Homebrew macOS links LLD and some support libraries dynamically. Their C++
types remain private to the backend, but in-process linking does not make
the compiler package independent of those dylibs. See
[release staging and macOS packaging limits](../building.md#release-staging).

---

## 2. CLI

### Argument encoding and filesystem boundary

On Windows the compiler uses `wmain`, not narrow `main`. Its CLI constructor
converts each UTF-16 argument once to UTF-8 with `WideCharToMultiByte(CP_UTF8,
WC_ERR_INVALID_CHARS)`, using a sizing pass followed by the conversion. This
preserves empty arguments, spaces, and supplementary Unicode. Invalid surrogate
sequences are rejected before option parsing, without replacement characters.
The existing `source-file.read-failed`, `driver.output-file-error`, and
`module.read-source` diagnostic IDs identify invalid source/general, output,
and dependency-source arguments respectively. No console code page is changed.

The shared narrow parser treats executable, positional input, output, and
`--module-source name=file` paths as UTF-8 via `std::filesystem::u8path`, not the
Windows active code page. CLI missing/duplicate-source diagnostics encode
their paths with `u8string`. Logical module names retain their ASCII syntax.
Native path objects are passed unchanged through `CompileOptions`; `SourceFile`
opens them with the filesystem-path stream overload and already uses UTF-8
for source/debug identities. Successful validation and textual-IR output
therefore do not require narrowing the CLI source/output paths.

The compiler service uses UTF-8 for module/output path diagnostics. Native
artifact and temporary-path construction preserves filesystem path objects;
suffixes are appended without narrowing, and backend/linker path strings use
UTF-8 at the C ABI boundary. Native Windows ARM64 Debug/Release regressions
pass for wide CLI conversion, source/output/temporary paths, failure paths,
and relocated product linking. This is not general Unicode-aware rendering
or acceptance evidence for other architectures.
Diagnostic argument/path text is UTF-8, but OS-provided error messages and
console rendering remain host-dependent.
Legacy source-language `readFile` narrow CRT behavior is unchanged.

Validation only:

```pwsh
joyeer source.joyeer
```

Write LLVM IR:

```pwsh
joyeer --emit-llvm output.ll source.joyeer
joyeer -O0 -gfull --emit-llvm output.debug.ll source.joyeer
```

Inspect concrete generic instances without creating an output file:

```pwsh
joyeer --report-instantiations source.joyeer
```

The deterministic report names each instance, its requiring call and its
unoptimized Joyeer IR instruction count; see
[supported features](supported-features.md). It can also accompany native
or LLVM output.

`--report-source-inputs` writes an opt-in, versioned receipt to stdout on
successful compilation. The first line is `joyeer-source-inputs 1`. Each
subsequent line contains the lowercase hex of the canonical source path
(generic UTF-8 spelling), a space, and the lowercase hex of the exact source
buffer parsed. An empty buffer leaves an empty field. The order follows
compiler traversal. The receipt includes any compiler-resolved standard
module sources actually parsed, but not embedded preludes, source sets only
validated for existence, manifests, or native linker inputs. It does not
reread source paths. Do not combine it with other stdout report options or
treat it as a complete native cache key. The report contains source bytes;
keep it local unless they are meant to be shared.

On Windows, Linux, and macOS, `--source-receipt <file>` writes the same parsed input
evidence to a new regular file, exclusively. Neither follows a final
symbolic link; macOS also rejects links in ancestor components. The binary form starts with
`joyeer-source-files 1` and LF. Each record is two decimal byte counts
separated by `:`, LF, then exactly the canonical path bytes and source
bytes. Records have no trailing delimiter. Fern places the receipt only in
a private build generation and removes it after verification.

Build a native executable:

```pwsh
joyeer -o output.exe source.joyeer
```

Produce an internal runtime object without application startup or linking:

```text
joyeer --module-name runtime.core --runtime-module runtime.core --emit-runtime-object runtime.o bindings.joyeer
```

`--runtime-module <name>` explicitly authorizes one supplied named unit;
repeat it to select more units. Unknown or duplicate selections are errors.
`--emit-runtime-object <file>` requires authorization for the named root,
uses `.o`/`.obj` code generation, and does not require a runtime archive or
an application `main`. It does not establish a general binary-module ABI.
`--runtime-core-module <name>` is `--runtime-module` plus a restriction: a core
unit may use only `Bool`, the integer and floating types and `Void`
([§19.4.7](../../specs/19-c-interop.md#1947-core-units-never-results-data-symbols-and-the-program-entry-point)),
and a use of anything else is `type-checking.managed-type-in-core-unit`. The
Joyeer runtime core (`lib/Runtime/core/`) is built this way.
See [C binding coverage](c-interop.md) for signatures, static/shared providers,
authorization boundaries, and acceptance gates.

Compile a named root source set and explicitly supply its dependency files
(example paths):

```pwsh
joyeer --module-name acme.app root1.joyeer nested\root2.joyeer --module-source acme.config=path\config.joyeer --module-source acme.config=other\parser.joyeer -o app.exe
```

`--module-name <logical.name>` selects named compilation mode and names the
root unit. It requires a valid, nonempty module name and at least one
positional source file. `--module-source <logical.name>=<source-file>` requires
named mode and supplies one dependency file. Repeating it with the same name
**adds files to one dependency module**; it does not declare duplicate modules.
A dependency name must also be valid and nonempty and cannot use the root
module's name. Names use the existing ASCII dotted-name syntax. Each complete
name is a logical identity, not a directory path or parent/submodule relationship.

Without `--module-name`, the legacy `joyeer input.joyeer` form accepts exactly
one source file and no dependencies. Multiple positional files or any
`--module-source` without a root name are errors. The old `--module-root` and
`--module` directory options have been removed as an intentional breaking
early-development interface change. They produce migration errors: replace
the root directory with `--module-name` plus explicit positional source files,
and each dependency directory with one `--module-source name=file` per file.
They are not aliases for the new options.

Imports that no supplied source set provides resolve against the compiler's
standard library, `<sysroot>/lib` described by `lib/index.toml`, where the
sysroot is the compiler executable's directory unless `--sysroot <dir>`
overrides it. Standard modules are loaded only when imported, may import each
other, and bring their native archives into the link only then. `--print-sysroot`
prints the root, and `--no-stdlib` disables the lookup. A supplied module with a
standard module's name takes precedence over the toolchain's copy. The index's
compiler version, target and configuration must match the running compiler
(`toolchain.library-mismatch`). Standard-module native library paths must be
relative without parent traversal (`toolchain.library-invalid`). The runtime
archive stays relative to the compiler executable even with `--sysroot`.
Neither lookup searches environment variables or `PATH`. See
[toolchain library staging and validation](../building.md#toolchain-library-layout).

CLI source paths resolve against the process working directory, including
dependency paths, not against the first source file or another module.
In the service API, `CompileOptions.moduleName` names the root unit,
`CompileOptions.sourceFiles` lists its explicit source files, and
`CompileOptions.modules` contains dependency `ModuleSources { name, files }`
records. The former `ModuleMapping` and `moduleRoot` API are removed, not
directory-discovery alternatives. Relative source files resolve against
`options.workingDirectory`, falling back to the process working directory when
it is empty. Source paths are canonicalized and sorted for deterministic
ordering. All supplied root and dependency sets must be nonempty, and every
path must exist and name a regular file. Duplicate source identities within
one module or across any supplied modules are errors, including aliases
through symlinks or hard links. Validation covers **all supplied sets** before
compilation of reachable dependencies, including unused dependency inputs.
Source files do not require a `.joyeer` extension, and their paths may contain
spaces; there is no extension-based filtering. Quote a CLI path containing spaces, or
the complete dependency argument, for example
`--module-source "acme.config=path with spaces\config.joyeer"`. Process APIs
should pass each path or `name=file` value as one argument without shell quotes.

Files in one module may be nested or unrelated on disk, and different modules
may select distinct files in the same directory. The compiler does not scan
directories, recursively or otherwise, add sibling files, read manifests, or
fetch dependencies. A build or package tool owns source-root and include/exclude
policy and supplies the selected file paths.

Files retain separate syntax trees, spans, and debug identities. The compiler
resolves file-local imports through the exact supplied names and compiles only
the reachable graph, rejecting unknown imports and cycles with diagnostics.
Public imported declarations support short names as well as full module
qualification. Short-name lookup retains lexical/prelude precedence and
diagnoses ambiguous imported names at the use; it does not merge modules or
re-export imports. See [module rules](../../specs/12-modules.md#123-imports).
Unused dependency sets are validated but not parsed. Output must not alias any
supplied source, including unused dependency inputs; on Windows this also
applies to the native output's sibling PDB cleanup path. Use `--emit-llvm`
instead of `-o` for textual IR, or omit both for validation and lowering only.

A native executable requires one root-module `func main()` returning `Void` or
`func main(args: [String]): Int` with a borrowing `args` parameter. The emitter
does not select a dependency module's `main` as the executable entry point. It
rejects multiple root-module `main` candidates, including distinct file-private
declarations, with an entry diagnostic instead of selecting the first.
Dependency functions named `main` are ordinary functions and need not have an
entry-compatible signature. The emitter
provides C-callable `joyeer_main_uses_arguments` and `joyeer_main` trampolines;
the latter receives a pointer to runtime-owned argument storage and returns
an `int64_t` status (zero for the parameterless form). No collection is passed
by value across the generated-module/runtime boundary. Missing or invalid
entry signatures are diagnosed rather than delegated to the linker. The
[runtime entry](runtime.md#process-entry-and-exit) owns argument
storage, cleanup, and exit-status validation.

Native executable linking has an explicit optimization policy: `-O2` is the
default, and `-O0`, `-O1`, `-O2`, or `-O3` may override it on the CLI. The
selected level controls the backend library's LLVM optimization and
code-generation pipelines on every platform. `--emit-llvm`
intentionally writes the pre-optimization backend IR so it remains
deterministic and inspectable.

Checked `Int` add/subtract/multiply lower to LLVM's signed
`*.with.overflow.i64` intrinsics, with a branch to the existing panic routine
on overflow. Checked `Int` divide/remainder first branch to panic for a zero
divisor, then for the pair `INT64_MIN` and `-1`, before executing LLVM `sdiv`
or `srem`. Division truncates toward zero; a nonzero remainder has the
dividend's sign. Both operations trap on the overflow pair, including
remainder, so neither can evaluate undefined arithmetic or produce LLVM
poison on these inputs. The panic messages match the checked C runtime
entry points.

Array reads and mutable projections call the source library's two-check addressor, emitted
`alwaysinline` even at O0, followed by a typed `getelementptr`. Every live array has a header,
so a zero data address implies a zero count and the upper-bound check rejects access.
The IR verifier checks the role identity and array element/result type;
construction and growth validate the allocation size using that same element
layout. An in-range access therefore needs neither a header stride lookup nor
a repeated offset-overflow check. This also handles byte, Boolean, padded
aggregate, nested, and zero-sized element layouts.

These checks are emitted at every optimization level. LLVM may eliminate
only checks proven redundant, not replace trapping arithmetic with unchecked
`nsw` operations. Expanded branches, panic calls, and accesses retain the
source operation's debug location. Array ownership, operand evaluation order,
append/growth, and destruction remain unchanged.

Postfix `?` uses the existing enum-tag branch, payload extraction, and return
instructions from Joyeer IR. The backend guards payload reads by the tag;
no separate runtime propagation operation is required.

Debug information defaults to off (`-g0`). `-g` and `-gline-tables-only`
enable line tables in the host format; `-gfull` adds lexical scopes, source
variables, and physical type metadata. `-gdwarf` selects DWARF 4, and
`-gcodeview` selects CodeView on Windows. Format selection and enable/disable
options compose in command-line order; for example `-gdwarf -g0 -g` produces
DWARF line tables. `-gauto` is `-gfull` except for macOS executable output:
if the selected compiler has no configured `dsymutil` path or that file
is missing, it emits a native executable without debug information. A
later explicit debug option cancels the fallback, and a configured tool
that fails still causes a build error. LLVM IR and object output do not
need `dsymutil`. Debug and optimization are orthogonal: `-O0` marks the
compile unit unoptimized, while `-O1`…`-O3` carry optimized debug flags without
changing the emitted pre-optimization instructions.

The graph's `Module::sourceFiles` table supplies one `DIFile` per real input
file. The compile unit uses the first root source; each source function,
lexical block, variable, and declared aggregate type selects its own file
from `SourceSpan::sourceId`. Line and column lookup uses that file's line-start
table and unshifted byte offsets. If an instruction location names a different
file from its enclosing scope, a `DILexicalBlockFile` preserves the scope's
function while selecting the location's file. This applies to both line-table
and full-debug emission, in DWARF and CodeView formats. The legacy single-file
`sourceInfo` form remains supported as source ID zero.

Native artifacts follow the host format. Windows CodeView keeps a sibling PDB
with the executable and embeds a CodeView debug-directory reference. Windows
DWARF is emitted by the same backend DLL and keeps DWARF sections in the PE
executable. ELF keeps DWARF sections in the executable; macOS runs `dsymutil`
after the in-process Mach-O link to create a sibling dSYM bundle. `-O0`
disables reference elimination
and identical-code folding for Windows debug links; optimized levels retain
them. Paths cross the DLL as UTF-8 C strings and LLD receives an argument
array, so user paths are not subject to shell expansion.

UTF-8 at the backend boundary does not imply end-to-end Windows Unicode path
support for every path or failure mode. The wide compiler entry and native
artifact/temporary-path preservation are integrated and compiled, with scoped
Windows x64 fern smoke evidence. Registered source/output/temporary-path and
backend regressions still need execution; the smoke workflow is not full
Unicode, native-platform, or release acceptance.

### C ABI lifetimes and failure contract

Options and their input buffers are borrowed for the duration of a call.
Diagnostic callbacks are synchronous; their message storage must be copied
if retained beyond the callback. The version string has static ownership and
must not be freed by a caller. Callbacks must not throw or recursively invoke
linking while the serialized LLD operation is active.

The intended boundary translates failures into status codes and diagnostics,
without exposing C++ exceptions or allocator ownership. The failure-path
gaps below mean it is not yet a complete recovery boundary.

---

## 3. LLVM type and ABI mapping

| Joyeer type | LLVM representation |
|---|---|
| `Int` | `i64` |
| `Bool` | `i1` |
| `UInt8` | `i8` |
| `String` | `{ ptr, i64 }` |
| role-bound library `Array<T>` | named `{ i64, i64, i64 }`; bit-identical to the C `JoyeerArray` on supported 64-bit targets |
| `Dict<K,V>` | `{ ptr, i64, i64 }` |
| user `struct` | named LLVM struct with declaration-order fields |
| enum / `Optional` / `Result` | named `{ i32 tag, [N x i64] payload }` |
| `inout T` / `initializing T` | opaque `ptr` |

Enum payload size is the maximum aligned case payload. Pattern lowering emits
source-ordered tag/literal tests and an unreachable miss, assuming frontend
exhaustiveness. Tag branches precede payload interpretation, including nested
patterns; the type checker accounts for refutable payload coverage.

Internal Joyeer calls pass value parameters/results as their LLVM types;
address parameters use pointers.

Joyeer function definitions and calls through function values share their
attributes, which come from the signature alone (`signatureAttributes`):

- `nounwind`, because a panic ends the process and nothing unwinds.
- `noalias` on each address parameter: an `inout` or `initializing`
  argument, a `mutating` receiver, or a deinit's value. The
  [Law of Exclusivity](../../specs/04-memory.md#44-the-law-of-exclusivity)
  gives the call the only access to that storage until it returns. C exports
  take scalars only, so no C caller supplies such a pointer.

Neither attribute changes the calling convention.

Every function the backend defines, including the generated ownership helpers
and the entry adapters, is `nounwind` and keeps an asynchronous unwind table
(`uwtable`, also set as the module flag) for debuggers, profilers and crash
dumps. Imported C functions are not marked `nounwind`; they keep their ABI
attributes and `noreturn` where their result is `Never`.

Any new way to form an address, such as `for &x in` (§6.3), user `yield`
accessors (§4.5.2), the views of
[decision 0039](../decisions/0039-non-escaping-views.md), or borrowed aggregates
passed by pointer, must keep the rule that one call never receives overlapping
storage through two address parameters. Otherwise the result is undefined
behavior that only an optimized build shows.

Runtime C calls follow a separate convention:
LLVM decomposes strings and collection handles into pointers/counts, or uses
out-pointers for aggregate results rather than passing C structs by value.
This avoids target-specific C aggregate calling-convention drift.

These layouts are private implementation choices, not source-language C FFI
or a stable Joyeer library ABI. Value semantics alone do not promise a C struct
layout, a one-byte `Optional<Bool>`, a register-only `Result`, or the absence of
platform unwind/startup metadata. Interoperability requires a separate layout,
calling-convention, and initialization contract.

---

## 4. Runtime boundary

The [runtime](runtime.md) owns process startup, value storage, collections,
printing, panics, and allocation-balance checking. The build-tree compiler
emits the Joyeer objects for the static archive linked into generated
programs. The archive has no LLVM/LLD dependency.

The emitter calls the runtime only for `print`, the byte conversions, string,
array and dictionary operations, ownership helpers, panics and the program
entry. It knows no host operation: the filesystem, processes, standard error
and input are ordinary `System` functions that reach the OS through
`@c_extern` bindings ([§18](../../specs/18-host.md), [runtime](runtime.md#host-operations)).

---

## 5. Known limitations

The native pipeline does not yet provide its final layout, optimization, or
verification guarantees:

- all four parameter effects are accepted; `consuming` supports owning locals,
  consuming parameters, temporaries, and field/subscript projections, while
  `initializing` supports whole mutable local/forwarded storage. Call-site
  and argument-evaluation exclusivity traverse the supported expression
  surface; [type-checking](type-checking.md#8-known-correctness-gaps) and
  [flow-analysis precision limits](semantic-analysis.md#precision-limits)
  remain documented separately;
- aggregate layout has no niche optimization and uses an `i32` tag plus an
  aligned payload buffer;
- all platforms use LLVM's per-module default optimization pipelines;
  no Joyeer-specific pass pipeline or LTO policy is configured;
- the object builder can generate source/function/instruction line tables or
  full lexical-scope/variable/type metadata with DWARF 4 or CodeView module
  flags; compiler-generated cleanup/plumbing is suppressed from line rows, but a derived `Equatable` witness
  (`Type.equals`) is an ordinary subprogram whose rows are on the type's declaration line, without
  `FlagArtificial` (its calls need locations; decision 0031);
- aggregate debug metadata currently supplies names and sizes with empty
  member lists, not field/payload debugger structure or optimized-value
  location tracking.

Conditional evaluation, guarded payload comparisons, prepared-operand cleanup,
and one-time stack allocation are covered by native regressions at O0 and O2.
See the [IR invariants](ir.md#7-evaluation-and-storage-invariants) and remaining
structural verifier limitations. Runtime and library limitations are described
in [runtime.md](runtime.md#limits-and-validation).

These gaps must be addressed in Joyeer IR or LLVM lowering without creating a
second execution pipeline.

### Native ABI hardening gaps

The following failure paths were identified from source and SDK contracts;
they are separate from the reproduced Unicode-path issue:

- Object output checks stream errors before closing and returns without
  clearing an observed error. LLVM 22.1.8's `raw_fd_ostream` can then terminate
  through its fatal-error destructor path instead of returning `FILE_ERROR`.
  Close-time failures also need explicit handling.
- Linux ELF argument/Clang Driver preparation occurs outside the exception
  guard used by the later linking call. The whole exported operation needs
  exception translation.
- The fallback textual-IR parser expects an accessible trailing NUL even though
  the C options describe a pointer/length pair. The internal `std::string`
  caller satisfies this; arbitrary C buffers need a defensive terminated
  copy inside the backend rather than an undocumented extra-byte requirement.
- Invalid C-ABI optimization values currently fall back to O2 instead of
  producing `INVALID_ARGUMENT`.
- Some unrecoverable LLD paths terminate the process; callbacks and fatal
  failures must not be described as universally recoverable status returns.

The C ABI smoke test covers version/platform queries, invalid zero-initialized
options, invalid wire versions, truncated Joyeer IR bytes, and null module
operations. An object-builder regression verifies generation directly from a
module with text disabled and invalid assembly supplied, at O0 through O3;
printing after each generation must still match the original portable module.
Output failures, structure-size boundaries, and broader callback contracts
still need dedicated coverage. Disk exhaustion and Linux exception paths were
not exercised by the Windows review.

---

## 6. Validation

Focused tests:

```pwsh
ctest --test-dir build -L llvm-backend --output-on-failure
ctest --test-dir build -L e2e --output-on-failure
ctest --test-dir build -L optimization --output-on-failure
ctest --test-dir build -L debug-info --output-on-failure
```

The existing host compiler unit file checks stderr's concrete signature,
error payload/matches, type/error-conversion rejections, and flat ABI emission
with full debug locations. The CLI unit file checks UTF-8 and Windows wide
input/output/dependency paths containing supplementary Unicode and spaces,
UTF-8 path diagnostics, empty wide arguments, and unpaired surrogate rejection
with existing diagnostic IDs. These CLI tests inspect parsing/path ownership;
they do not assert that native linking is Unicode-complete.

The Clang executable is an optional test tool, not a product linker. The
independent textual-IR oracle and many native-executable regression tests are
registered only when `JOYEER_CLANG_EXECUTABLE` is found at configuration time.
`E2EEntry*` is an exception: those fixtures use the embedded linker and
register without the Clang driver. Check the configure message and
discovered tests before treating a label run as the full native acceptance suite.

When available, those tests use Clang to independently validate textual IR
and the host's `joyeer-backend` shared library to compile and link native
Joyeer programs. They verify compiler output and debug-info metadata in both
DWARF/CodeView modes and make the configured Clang emit objects containing the
corresponding DWARF `.debug_line` and Windows CodeView `.debug$S` sections.
`BackendAbiTests` is compiled as C and checks the shared library's C
ABI/version without exposing C++ types. Native artifact tests additionally
validate no-debug output, Windows PDB source and line records, embedded
Windows/ELF DWARF sections, platform artifact retention, safe metacharacter
paths, and refusal to overwrite output/PDB directories.

`E2EExecutableCompilationUnitsO0`, `E2EExecutableCompilationUnitsO1`,
`E2EExecutableCompilationUnitsO2`, and `E2EExecutableCompilationUnitsO3`
exercise the explicit source-set graph at each optimization level.
`E2EExecutableCompilationUnitsDebug` covers the same compilation-unit
boundary with debug information. The fixtures include nested source paths and
a directory containing spaces while retaining per-file debug identities.

Optimization tests verify the default and all accepted CLI levels, then
compile at `-O2` and prove checked integer overflow and array bounds still
terminate with their runtime diagnostics. Runtime traps and ownership-heavy
end-to-end tests are detailed in [runtime validation](runtime.md#limits-and-validation).
`E2EOptimizationEquivalence_*` also compares stdout, stderr, and exit status
of self-contained native fixtures at `-O0` through `-O3`.

---

## 7. Performance and footprint measurement

The [language cost goals](../../specs/00-preamble.md#012-cost-goals) are not
measured performance parity or a fixed binary-size budget. Before adopting
numerical acceptance thresholds, establish reproducible workloads and record:

1. Target architecture, OS/SDK, compiler revision, optimization level, debug
   mode, C-runtime linkage, and whether LTO or stripping was used.
2. Generated-program sizes separately from the compiler/backend package;
   embedding LLVM in the compiler does not make it a program runtime dependency.
3. Allocation count, peak live storage, copied bytes, and final cleanup
   balance. Zero outstanding allocations at exit demonstrates cleanup for
   that workload, not allocation-free execution or low peak memory.
4. Equivalent ownership, error-handling, overflow, and bounds semantics in
   comparison implementations.
5. Ordinary and consuming copies, nested collections, mutation-heavy
   workloads, and failure paths at multiple optimization levels.
6. Results on supported platforms rather than extrapolating from one host.

Account for atomic allocation-balance updates and indirect collection
clone/destroy callbacks as real costs even without GC/ARC. Repeated string
concatenation can copy the growing prefix many times. Copy elision, check
elimination, and any future container-to-stack promotion must preserve
ownership, destruction, and observable behavior; none is a blanket guarantee
that every allocation, copy, or check disappears.

### Module lookup timing sample

On native Windows x64 on 2026-10-20, the Release compiler built with MSVC
19.51.36260 and LLVM/LLD 22.1.8 compiled the seven fern sources and generated
platform source as `fern.app`, using `-O0 -gfull --emit-llvm`.
After one warm-up invocation, five sequential process-wall-time measurements
had medians of 210.1 ms at `8c0e905` and 142.8 ms with the module-local
destruction analysis and source-identity indexes, approximately 32% lower.
The before/after LLVM output was byte-identical.

This is a local compilation-to-IR sample including process startup and file
I/O, not native linking, a clean C++ build, generated-program performance,
or a cross-platform speed guarantee.

### Phase 2 generics completion sample

On native Windows x64 on 2026-11-12, the Debug MSVC compiler/runtime builds
with LLVM/LLD 22.1.8 and static CRT compared `3feb624` with `dd059d9` plus
the Phase 2 completion changes. Both compilers consumed the same eight fern
sources (including the generated Windows platform source) or the four
web-server sources listed in its `project.toml`. Standard-library sources
were unchanged. Generated programs used `-g0`, the optimization below, and
the default linker settings, without additional LTO or stripping flags.

Each compiler had one warm-up per workload/profile, followed by five
alternating process-wall-time samples. Times include frontend, LLVM,
native code generation, linking, startup and file I/O, not a C++ rebuild.
Code bytes are the PE `.text` virtual size; executable bytes are the full
file. Both sizes were unchanged:

| Workload | Program optimization | Before median (ms) | After median (ms) | Code bytes, both | Executable bytes, both |
|---|---|---|---|---|---|
| fern | `-O0` | 2245.0 | 2244.6 | 566966 | 602624 |
| fern | `-O2` | 3546.3 | 3579.5 | 265014 | 299008 |
| web server | `-O0` | 1028.7 | 1042.7 | 239910 | 268288 |
| web server | `-O2` | 1683.1 | 1695.4 | 150454 | 178176 |

The measured medians ranged from effectively unchanged to 1.4% higher,
with overlapping samples. This is not a statistical
no-regression or cross-platform claim. Neither workload currently uses
user-defined generics, so both instantiation reports are empty: this sample
measures compiler overhead and existing-program footprint, not the cost of
many instantiations. No additional cost budget or automatic CI/fern report
archiving is introduced on this evidence. Program `-O2` here does not
constitute Release-host or full-platform acceptance.

### Function attribute sample

On native Windows x64 on 2026-11-30, two Release compilers built from the same
tree with MSVC and LLVM/LLD 22.1.8 compared `ff2737be` with the `nounwind`,
`noalias` and `uwtable` attributes described in
[section 3](#3-llvm-type-and-abi-mapping). Both built the array, dictionary
and string programs of [benchmark/workloads](../../benchmark/README.md) at `-O0` and
`-O2` with `-g0`, and each script's `measure` command ran 15 interleaved pairs.

- No workload got faster. Every dictionary and string ratio was between 0.994
  and 1.007, and executable sizes were byte-identical.
- `array_index` at `-O2` measured 1.060 (95% interval 1.055 to 1.068). Its hot
  loop is instruction-for-instruction identical in both executables, and the
  code moved by 16 bytes, so this is a code-placement effect, not a code
  change.
- `array_nested_destroy` at `-O2` measured 1.022. Its destroy loop changed
  register allocation.

The attributes do not help these loops because element addresses are integers
turned into pointers. After each element store, the loop reloads the array's
count and data pointer from the stack, because LLVM cannot prove that the
store did not overwrite the array header. A parameter attribute does not
survive that once the loop is inlined. Typed element pointers with provenance
would remove the reload ([plan 0014](../plan/0014-systems-language-readiness.md),
Phase 5).

This is one machine and one configuration, not a cross-platform claim.
