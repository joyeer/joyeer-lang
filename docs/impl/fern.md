# Fern Module and Workspace Manager

`fern 0.1.0` is written in Joyeer. It resolves manifests to explicit source sets
and invokes the compiler; it does not change the
[language module definition](../../specs/12-modules.md). The compiler CMake
version remains `0.0.1`, independently of the tool's `0.1.0`. The module and
workspace schemas both remain version 1 during unreleased development;
the numeric version alone is not sufficient build provenance.

## 1. Canonical organization

Each `project.toml` describes exactly one named source compilation unit.
It owns its sources, direct declared dependencies, kind, and optional
executable basename. There is no package/target-to-module mapping layer.

```toml
schema-version = 1

[module]
name = "example.core"
kind = "source"
sources = ["src/core.joyeer"]
dependencies = []
```

An executable or test module requires `output`:

```toml
schema-version = 1

[module]
name = "example.app"
kind = "bin"
output = "example"
sources = ["src/main.joyeer"]
dependencies = ["example.core"]
```

`kind` is `source`, `bin`, or `test`. A `source` module is supplied as
dependency source; it has no standalone library artifact or stable binary
ABI and must not declare `output`. Test programs are separate modules with
their own manifests and entries, not extra units hidden inside one manifest.

Standard modules that ship with the compiler (`Foundation`, `System`, and
`Compression` when built) need no workspace member: fern reads
`<compiler directory>/lib/index.toml` when an external logical name must be resolved, lets a module list them in
`dependencies`, and the compiler resolves them when imported. A workspace
member with a standard module's name takes precedence, which is how the library
modules in this repository's root workspace are developed. fern does not honor a compiler-side
`--sysroot` override. Compiler/runtime construction
and the first fern bootstrap remain CMake responsibilities, not new fern
module kinds.
Native-backed source modules can additionally declare:

```toml
native-bindings = true
native-libraries = ["native/library.a"]
```

Both fields are optional, defaulting to `false` and `[]`. `native-bindings`
must be a Boolean and explicitly authorizes only that module's restricted
C declarations/calls via `--runtime-module`. Importing a module never grants
the caller these privileges. `native-libraries` is an ordered array of
relative file paths without parent traversal, resolved against the module's
directory and forwarded as explicit `--link-library` inputs. The same
1024-entry, duplicate-path, and decoded-string limits as source lists apply.
These files must already exist, including during `check`; they are validated
by the compiler. Only the selected dependency closure contributes bindings
and libraries. Unknown/repeated keys and malformed values are errors.

Executable and test modules can add ordered `native-search` and `native-libs`
arrays within `[module]`, plus optional additive platform tables:

```toml
[native.windows]
libs = ["ws2_32"]

[native.linux]
search = ["native/lib"]
libs = ["m"]
```

The only platform table names are `native.windows`, `native.linux`, and
`native.macos`, with `search` and `libs` as their only keys. Relative search
paths are based at the owning manifest, reject parent traversal, and can be
`.`. Names follow the [compiler's logical library syntax](c-interop.md#3-static-and-dynamic-providers).
`check` validates the manifest but does not pass executable-only options to the
compiler. A build passes common inputs before the active platform inputs;
other platform tables are parsed but not used. These fields do not propagate
through dependencies and are rejected on `source` modules.

Fern does not compile C, fetch dependencies, discover native providers itself,
or deploy shared libraries. CMake can stage
platform-specific manifests, as the optional [Compression](compression.md)
package does. Treat manifests with native privileges and libraries as trusted
build inputs, not a sandbox.

A workspace owns only its explicit member directories:

```toml
schema-version = 1

[workspace]
members = [".", "core", "tests"]
```

A member directory that contains a `workspace.toml` is a nested workspace: it
expands to that file's members, whose paths are relative to its directory and
must not leave it. Any other member directory is one module. The member `"."`
is always the workspace's own module, so a workspace can include the module that
sits beside its `workspace.toml`. Nesting is limited to depth 8, and the whole
project to 256 modules. Logical names must stay unique across all nested
workspaces. The repository's root `workspace.toml` lists `tools/moss`, which is a
workspace of its own.

Each member has a `project.toml`. `"."` includes a root module; directory
nesting does not imply logical submodules or automatic membership.
The workspace has no own sources, module name, or merged dependency list.
There is no upward discovery; nesting is only through listed member directories.

Member dependencies resolve by exact logical module name within the loaded
workspace. Membership does not make all members available to every compiler
invocation: only the selected module's declared dependency closure is passed.
Transitive modules in that closure remain available to the compiler; strict
direct-import allowlists are not implemented. The compiler determines actual
imports and preserves separate visibility/source-location boundaries.

An optional `path-dependencies = ["../shared"]` array in `[module]` selects
other local **source** modules by directory. Each path is relative to the
declaring `project.toml`; `..` is allowed for this field because dependencies
can be outside the workspace. Each directory must contain an ordinary
`project.toml`. Source and native-library path rules are unchanged. Path
dependencies are added to the module graph, not to the list of buildable
workspace members. Existing logical-name dependencies still resolve exactly.

Physical manifest and directory identities deduplicate aliases. A hard-linked
manifest used from different directories is rejected because relative source
paths could denote different files. Different manifests with the same logical
name and cycles (including those reached through an alias) are errors. The
explicit root or workspace member spelling takes precedence; otherwise, the
first spelling discovered in deterministic traversal determines the lexical
base for outgoing paths. The operating system resolves that spelling. The
Windows loader uses lexical Win32 full-path normalization between hops so
repeated `..` components do not inflate an otherwise short path. POSIX keeps
the spelling rather than folding `..` across symlinks. The
project limit of 256 modules includes distinct local dependencies after
deduplication; the loader also bounds physical probes to 4096 path references.
Repeated decoded entries in an array are errors; different spellings of one
identity contribute one edge. Path-only modules cannot be selected as check or
build roots. Exact logical-name lookup uses the entire loaded graph before
falling back to the compiler's standard module list. These are mutable local
inputs, not locked snapshots, remote packages, or confined paths.

## 2. Commands and selection

| Command | Behavior |
|---|---|
| `--help`, `--version` | Used alone; no manifest or compiler required |
| `init <directory> --name <module>` | Create one module in a new/empty directory with an existing parent |
| `check` | Check/lower all selected module kinds without native outputs |
| `build` | Build selected `bin` modules |
| `run` | Build/run exactly one selected `bin` module |
| `test` | Build/run selected `test` modules serially |
| `clean` | On supported Linux filesystems and local APFS, remove recognized `bin` and `test` generations; both profiles by default, Release only with `--release` |
| `lock` | On Linux and macOS, resolve exact remote source pins and publish the workspace lock |

Project commands accept:

- `--manifest-path <file>`: one root module; defaults to current-directory
  `project.toml`.
- **Or** `--workspace <file>`: an explicit workspace manifest.
- `--compiler <path>`: override executable discovery.
- `--module <logical-name>`: select one member by exact name, not output
  basename. This option also works with `check`.
- `--release`, `--verbose`.
- `run/test` alone accept `--` followed by unchanged child arguments.

The two manifest-selection options are mutually exclusive, including repeated
uses. No workspace is inferred from a filename, parent directory, or adjacent
file. A standalone module can load explicitly listed path dependencies without
a workspace; a logical-name dependency must already be in the loaded graph
or in the selected toolchain's standard module list.
`clean` needs only the supplied workspace or root manifests, not a compiler
or usable dependencies. It does not accept `--compiler` or `--verbose`.

### Locked remote packages

Linux, macOS, and Windows accept `git-dependencies` and
`registry-dependencies` in `[module]`; see [decision 0036](../decisions/0036-fern-remote-package-locking.md)
for the exact pin, path, archive and lock formats. Remote packages are
source-only and do not supply native bindings, dependencies by local path,
or acquisition hooks. Registry packages require a build with Compression
enabled. Windows requires a local NTFS workspace.

Run `fern lock` explicitly after editing remote pins, then commit `fern.lock`
with the manifests. A local-only graph has no lock. `check`, `build`, `run`,
and `test` never change the lock. `--offline` never launches transport;
`--frozen` may fetch missing bytes for the exact locked identity. Both
reject an invalid lock, a stale graph, or a corrupt cached payload.
Changes to a package's logical module name or digest do not silently update
a locked build. Do not commit the local `.fern/` cache.

The bundled Linux and macOS transport needs Git and curl at `/usr/bin/git` and
`/usr/bin/curl` for online acquisition only. Builds using verified cached
packages do not need either tool. Set `FERN_PACKAGE_TRANSPORT` only to a
trusted absolute local executable, or leave it unset to use the bundled
transport. Fetches use public HTTPS without implicit credentials; a private
trust store can be configured with `FERN_PACKAGE_CA_BUNDLE` on the bundled
transport. Fern verifies limits, integrity and the resolved dependency
graph before giving any remote source to the compiler.
On Windows, the bundled transport uses System32 `curl.exe` for registry
acquisition. `FERN_PACKAGE_CURL` can select an absolute alternative, and
`FERN_PACKAGE_GIT` must name an absolute trusted Git executable with the
OpenSSL HTTPS backend. Windows curl must accept `--no-ssl-auto-client-cert`.
Windows runs the client in a job with a deadline and memory
limit and checks scratch sizes during the download. The checks bound the
published bytes, not each individual disk write. Offline mode uses no client.

Without `--module`, `check` selects all members, `build` selects bins, and
`test` selects tests. `run` requires exactly one bin. Unknown modules or
ineligible kinds are status 2; no native artifacts are created by validation
or selection failures. An empty test selection prints `0 tests` and succeeds.
Source-only workspaces can be checked; their default bin build has no outputs.

`init` accepts `--kind source|bin|test` (default bin) and `--output <name>`.
For bin/test, omitted output defaults to the last logical name component if
it is a portable artifact name. Logical names are never inferred from paths
or converted from package-name spellings. Source modules reject `--output`.
Initialization uses exclusive writes, refuses nonempty destinations, creates
no missing ancestors, and retains partial state after failures without
recursive rollback.

Fern chooses the compiler in this order:

1. `--compiler <path>`, if supplied.
2. `JOYEER_COMPILER`, if set. An empty value is an error.
3. `joyeer` (`joyeer.exe` on Windows) beside the running fern executable.
4. The first matching candidate in the caller's `PATH`, left to right.

Explicit and environment paths are interpreted relative to the caller, not
the project, and are never replaced when they fail. Automatic discovery
ignores empty and relative `PATH` entries, scans `:` on POSIX and `;` on
Windows (respecting enclosing quotes), and accepts only ordinary executable
candidates (no final links).
It does not search the current directory implicitly, use `PATHEXT`, invoke
a shell, or retry with another compiler after a selected one fails.
`lib/index.toml` is read beside the selected path, following final POSIX
compiler links for index lookup only. If the manifest graph needs no standard
module lookup, a compiler is not needed until there is a module to build or
check. In environments where the
process's image path cannot be queried (for example Linux without `/proc`),
use `--compiler` or `JOYEER_COMPILER`.

`fern --module` is a tool selector, not the compiler's removed
directory-based `--module` option. Compiler inputs still use `--module-name`
and `--module-source`.

```powershell
$compiler = (Resolve-Path '.\out\build\arm64-debug\bin\joyeer.exe').Path
$fern = (Resolve-Path '.\out\build\arm64-debug\bin\fern.exe').Path
& $fern init .\hello --name hello.app --output hello
& $fern check --compiler $compiler --manifest-path .\hello\project.toml
& $fern run --compiler $compiler --manifest-path .\hello\project.toml

& $fern check --compiler $compiler --workspace C:\Source\Moss\workspace.toml
& $fern run --compiler $compiler --workspace C:\Source\Moss\workspace.toml `
    --module moss.app -- --help
& $fern test --compiler $compiler --workspace C:\Source\Moss\workspace.toml --release
```

Check each exit status before proceeding. Programs/tests run with user
permissions and inherited environment/stdin/stdout/stderr.

## 3. Manifest validation and diagnostics

The shared schema-directed TOML 1.0 profile supports bare keys, comments,
LF/CRLF, single-line basic/literal strings, and nonnested string arrays with
comments, multiline layout, and trailing commas. Basic strings decode the
TOML escape set, including Unicode scalar escapes. Invalid UTF-8, forbidden
control bytes, surrogate escapes, invalid Unicode, lone CR, duplicate keys,
unknown fields/tables, wrong types, or trailing input reject.

Root `schema-version` precedes the single table and accepts legal TOML integer
spellings of its expected value. Both module and workspace schemas are 1.
Quoted/dotted keys, array-of-table headers, inline tables, nested arrays,
multiline strings, dates, and floating-point values are unsupported.

| Bound | Inclusive maximum |
|---|---:|
| Each manifest | 65536 original bytes |
| Decoded string | 4096 bytes |
| Workspace members | 256 |
| Sources/dependencies/native libraries per module array | 1024 strings |

Every module requires name/kind/nonempty sources/dependencies. Bin/test output
names are portable ASCII 1..64 bytes; logical names follow the compiler's
dot-qualified identifier grammar. Bin/test names must also be valid artifact
directory components on the host. Windows and macOS reject case-colliding output
module names; equal executable basenames in different modules are allowed.

Source paths and member directories are relative, not absolute or
parent-traversing. Members may use `"."`; source entries cannot be directories.
Windows rejects device, ADS, and trimming-alias spellings. Duplicate normalized
lexical entries reject; these checks are not canonical filesystem identity.
Physical source aliases within a supplied compilation graph are checked by
the compiler. The tool does not provide a workspace-wide physical identity
service for unrelated source units.

All member and path dependency manifests are loaded and their entire declared
dependency DAG validated before selection, including unrelated members and cycles.
Unknown dependencies, duplicate logical names, and cycles reject before build
effects. Traversal is iterative and bounded by the loaded project limits.

Module documents are classified and read with `readIdentifiedFilePrefix`;
the bytes and file identity come from the same opened ordinary file.
Workspace documents and the compiler index are not graph vertices and still
use `readFilePrefix` after classification. Both reads limit input to 65537
bytes so the parser can reject oversized input. Final symlinks, devices, and
FIFOs reject. Ancestor resolution and later lookups remain host behavior;
this is not confinement.

Parse/graph diagnostics identify the offending member manifest and its
original byte-based line/column. Original member text is retained during
loading and graph validation, not replaced with workspace coordinates or
carried into a successfully resolved project. Graph errors identify their
owning module separately from the diagnostic byte offset; graph diagnostics
currently point to that member's `[module]` header. Host/selection/progress
diagnostics use stderr. Help/version/test summaries use stdout.

Statuses are 0 for success, 1 for manifest/build/host/nonzero-child failures,
and 2 for usage/selection errors. Failed diagnostic writes return 1. Full
native child/compiler statuses and signals remain in messages.

## 4. Paths, execution, and bootstrap

Sources resolve relative to **their owning module manifest**, not the
workspace, caller, or first source file. Module/source sets and selections
are sorted deterministically. Diamonds visit each shared dependency once.
The compiler receives one root name, explicit dependency source mappings,
profile flags, native-only `-o`, and explicit root files after `--`.

Compiler cwd remains caller `"."`. Child cwd is the workspace directory for
workspace commands or the module directory for standalone commands. This
preserves workspace-level test resources without adding a per-module run-cwd
configuration.

`build --bin-dir <directory>` instead writes each built executable to
`<directory>/<output><host suffix>`, creating one missing directory level. There
is no generation: the file is replaced in place by the compiler, so a failed
build can leave a partial file, and the repository build uses it to place `moss`
beside the compiler. It is valid once and only for `build`; `run` and `test`
keep their generations.

Debug uses `-O0 -gfull` except for macOS native builds, where `-O0 -gauto`
lets the selected compiler omit debug information when its configured
`dsymutil` is missing. A compiler override used for macOS native Debug
must support `-gauto`. Release uses `-O2 -g0`. Native generations are exclusively
claimed at `target/<profile>/<logical-module>/build-1` through `build-128`.
On macOS, dots in the module directory name become hyphens (`sample.app`
becomes `sample-app`); the compiler and lockfile still use `sample.app`.
This keeps writable generations out of directories macOS treats as application
bundles. Hyphens cannot occur in logical module names. `clean` leaves older
dotted directories untouched.
The artifact uses the module's output basename and host suffix. Generation
directories therefore do not collide when two modules both output `app`.
Builds never reuse or populate an existing generation or silently run it
after a failed rebuild. A successful compiler completion still requires a
regular-file artifact.

On Linux 5.6+ with a supported local filesystem, local macOS APFS, or local
Windows NTFS,
ordinary native builds hold a shared advisory lock on the open project directory for the entire command,
including child execution. They claim each generation relative to open
directory handles and publish an exclusive `.fern-generation-v1` marker naming
its expected executable after the compiler and any synchronously run child
finish. An interrupted or abandoned generation can remain staged and is not
eligible for cleanup; the compiler or child could still be using it. If
anchored opens are unavailable, builds can leave unmarked generations, with
a diagnostic.
`clean` needs an exclusive lock and fails on contention rather than deleting
live output. It does not follow links or enter mounts below the project root.
It preserves legacy unmarked generations and unrelated paths; it reports
unexpected files in a marked generation rather than deleting that generation.
The inventory includes the Debug dSYM bundle on macOS and the PDB on Windows.
It retires a marked generation by rename before removing it, so a later
`clean` can resume interrupted deletion. `build --bin-dir` rejects a managed
generation on these hosts; clean does not track otherwise unowned output paths.
In-place builds hold an exclusive lock on their own project directory.
Do not direct in-place builds into another project's output tree.
Automatic cleanup and default cache reuse are not enabled. This assumes trusted
local project files; the lock coordinates cooperating Fern processes
and does not prevent an unrelated writer from renaming paths. Windows rejects
reparse points, including junctions, in the anchored path.

Declared dependencies select the set of sources passed to the compiler, not a
strict direct-import allowlist. Code may import a transitive module in the
supplied closure. Fern does not scan sources or enforce direct imports.

### Opt-in build cache

`build`, `run`, and `test` accept `--cache-toolchain <identity-file>`
instead of `--bin-dir`. Use it only with an immutable, externally
fingerprinted native toolchain and a stable build workspace. The identity
file contains the LF-terminated header `fern-sealed-toolchain 1` followed by
four lines of 64 lowercase hex digits: compiler, backend/runtime,
standard-library, and SDK/native-link environment identities respectively.
They must cover the actual files and lookup rules, including default
libraries, linker scripts, loader and backend dependencies. Regenerate the
identity whenever the sealed installation or its native search behavior
changes. Fern does not infer a seal from mutable paths or timestamps.

Cache objects under `.fern/build-cache` are copied into a fresh generation
and hashed before execution. Corrupt or incomplete data does not become an
executable hit. On macOS, a Debug entry includes the executable, the dSYM
property list and DWARF image, and any relocation record produced by `dsymutil`.
Without a dSYM, a Debug invocation builds fresh and does not publish to the
cache. Include `dsymutil` and its lookup in the seal when it is available.
On Windows, a Debug hit restores both the EXE and PDB before execution.
If either object or its inventory is incomplete or corrupt, Fern rebuilds.
The ordinary `clean` removes marked output generations,
not the immutable package or build cache. See [decision 0037](../decisions/0037-fern-cache-publication.md)
for the fingerprint and publication boundary.

All selected plans are assembled before effects. Tests continue after
ordinary compile/nonzero-child failures and report pass/build-fail/run-fail
counts; filesystem, stderr, launch/wait/missing-artifact failures and a signaled
compiler abort the suite.

The [manifest parser](../../tools/fern/manifest.joyeer) owns single-document
syntax and field validation. The
[project loader](../../tools/fern/project.joyeer) owns cross-member name
resolution and whole-graph validation. A resolved project stores one record
per module containing its definition, owning directory, manifest path, and
validated dependency indexes, rather than parallel metadata arrays.
The [planner](../../tools/fern/planner.joyeer) traverses those indexes
without resolving names again; the
[executor](../../tools/fern/executor.joyeer) owns filesystem/process
effects. This separation does not add a public library ABI or alter compiler
module semantics.

Fern uses [Foundation](../../lib/Foundation/text.joyeer) for byte slicing,
UTF-8 validation, and decimal formatting. Slices clamp out-of-range endpoints,
return an empty string for empty or inverted ranges, and use bounded chunks
and pairwise concatenation to avoid quadratic prefix copying. UTF-8 validation
scans the bytes and accepts embedded NUL as valid UTF-8; fern separately
rejects NUL in host text. Decimal formatting handles all `Int` values,
including the minimum value.

[System path helpers](../../lib/System/path.joyeer) recognize separators and
extract or trim directory paths by scanning their bytes, using the explicit
syntax selected by `System.isWindows()`. The selection uses the compilation
target, not a runtime host probe. These helpers do not validate paths, resolve
them against the filesystem, or establish confinement. Fern keeps its own
manifest and path validation rules and uses
[System formatters](../../lib/System/messages.joyeer) for host errors and
process outcomes, preserving the numeric platform codes.

The maintained sources plus generated platform source compile in
`fern.app`: common, CLI, manifest, **[project loader](../../tools/fern/project.joyeer)**,
planner, executor, output operations, and entry. The explicit
[CMake bootstrap](../../tools/fern/CMakeLists.txt) remains an `ALL` target,
enabled by default, without a preinstalled fern or Python requirement. The
build-tree compiler resolves `Foundation` and `System` from its staged
standard library. Fern's build output depends on the staging stamp so
restaging rebuilds fern. Configure stages the same source files with a
schema-1 [self-build manifest](../../tools/fern/project.toml.in) that declares
both direct dependencies.
Debug PDB/dSYM byproducts, platform fallback, and install components are
unchanged; see [building](../building.md#fern-bootstrap-and-acceptance).

Version ranges, automatic native toolchain identity, general process capture/timeouts, and
portable remote acquisition are not implemented. Portable durable publication, release
notices, and general Unicode diagnostic rendering remain separate
contracts in the [remaining plan](../plan/0001-package-manager.md).

### Standard-library adoption validation

The helper migration passed [full macOS ARM64 validation](supported-features.md#standard-library-validation)
in Debug and Release. This included `FoundationTests`, `SystemTests`, and the
bootstrap, self-build, relocated-install, and test-runner gates;
`Fern.TestRunner` verified that a failing suite returns nonzero. Removing
the generated standard-library stamp restaged the library and rebuilt fern
and its fixtures in each configuration. Repeating the build without
invalidating the stamp did not recompile them.

On Windows ARM64 and Linux AArch64 (WSL2), the
[toolchain layout gates](../building.md#toolchain-library-layout) passed in
Debug and Release. The local Debug installer separately staged the archive,
library index, and module packages, and the relocated compiler compiled
and ran a program that imported `System`.

On 2026-11-29, native LLVM 22.1.8 validation of `ad7a5bc` with the initial
anchored-output and source-receipt patch passed unfiltered CTest on Windows
ARM64 (Debug 2319/2319, Release 2318/2318) and Linux AArch64 under WSL2
(Debug 2298/2298, Release 2297/2297); all four root `fern test` runs passed
7/7. Subsequent Linux lock and cleanup changes passed the focused fixtures
with Fern compiled at `-O0` and `-O2`. This is not macOS or x86-64 evidence.

`ModuleServiceTest.TheSystemLibraryChecksForEveryTargetPlatform` resolved
and type-checked `System.isWindows()` for Windows, Linux, and macOS targets.
`SystemTests` exercised native path selection on macOS ARM64. The migration
was not run natively on Windows or Linux in this validation.

### Windows ARM64 package and cache validation

On the Windows ARM64 working tree based on `d2777bd`, LLVM/LLD 22.1.8,
MSVC 14.52.37025 and Windows SDK 10.0.28000.0 built the native NTFS
operations and package companion. The final `scripts/validate.py` run
passed unfiltered CTest 2325/2325 in Debug and 2324/2324 in Release,
without retries or skips, and root `fern test` 7/7 in each. Both ran
`Fern.HostFailures` and `Fern.Installed`; Debug also ran
`DebugInstallerRelocatesStandardLibrary`. `Fern.Clean` checked sharing contention,
junction rejection, and interrupted cleanup. `System.ConcurrentFilePublication`
verified a single no-replace winner, complete replacement, and rejection
of junctions. `Fern.BuildCache` verified that a restored EXE's CodeView
basename, GUID and age match its restored PDB, that incomplete inventories
miss, and that corrupt read-only entries do not stop a fresh build.
`Fern.LockedPackages` checked corruption, competing updates, and exact
frozen fetches with an unchanged lock. `Fern.PackageTransportHttps`
acquired Git and registry packages over loopback HTTPS and ran them offline.
See [Release staging](../building.md#release-staging) for the relocated
production run. Native flush success is not a storage-fault recovery test.

### Linux package and cache validation

On 2026-11-29, Linux AArch64 under WSL2 passed the full LLVM 22.1.8
validator with the package transport and opt-in cache on top of `ad7a5bc`:
unfiltered CTest 2301/2301 in Debug and 2300/2300 in Release, and root
`fern test` 7/7 in both. `Fern.PackageTransportHttps` exercised the shipped
Git and registry transports against a loopback TLS fixture; `Fern.LockedPackages`
covered concurrent lock updates, exact cache bytes, frozen fetch, and offline
transport exclusion. `Fern.BuildCache` verifies hit, invalidation, and
corruption behavior without enabling reuse for ordinary builds. Production
packages passed independent repeat staging and relocated online/offline
smoke runs; see [Release staging](../building.md#release-staging).
The dependency audit still needs a redistribution decision for the SDK
shared libraries and platform support files; the package does not bundle
Git or curl.

The same feature patch passed full Windows ARM64 validation (Debug
2319/2319 and Release 2318/2318 CTests, with `E2EEquatableContainersO0`
passing on the Release rerun); root `fern test` passed 7/7 twice. These are
compatibility results, not evidence that locked packages or cache reuse work on Windows.

On 2026-11-29, a separate QEMU AArch64 guest running Ubuntu 24.04.5 LTS on
ext4 with LLVM/Clang/LLD 22.1.8 validated the working tree based on
`3f56094f`. All 920 transferred source files matched the local snapshot.
Using verified local copies of the pinned miniz and GoogleTest sources,
`scripts/validate.py --no-retry` passed unfiltered CTest 2302/2302 in Debug
and 2301/2301 in Release, with no skips. Root `fern test` passed 7/7 in both.
Both configurations passed `Fern.HostFailures`, `Fern.Installed`,
`System.ConcurrentFilePublication`, `Fern.Clean`, `Fern.LockedPackages`,
`Fern.PackageTransportHttps`, and `Fern.BuildCache`. Debug also passed
`DebugInstallerRelocatesStandardLibrary`. This is Linux ARM64 compatibility
evidence, not an x86-64 release audit.

The shared changes for the Windows port were also checked on Linux AArch64
under WSL2 with LLVM/Clang/LLD 22.1.8. The `d2777bd` working-tree snapshot
passed `scripts/validate.py --no-retry`: CTest 2302/2302 in Debug and
2301/2301 in Release, and root `fern test` 7/7 in each. Both runs included
the updated loopback Git and registry acquisition, offline execution, and
the native release-install inventory check.

#### Linux ext4 storage-fault recovery

The QEMU production Release also passed a separate ext4 block-replay
test. A disposable AArch64 guest recorded 429 block-log entries through
Linux 6.8's `dm-log-writes` target during initial lock creation, lock
replacement, and sealed build-cache publication. The test reconstructed
56 disk images at flush and force-unit-access boundaries and at operation
checkpoints. Fresh guests replayed each ext4 journal and checked the
workspace with the same sealed toolchain.

Until publication, an interrupted first lock could be absent, and a
replacement could recover either the complete old or the complete new
lock. Whenever a lock was present, the matching package ran offline.
A visible build-cache record always named a digest-verified executable;
it yielded a hit, and an absent record yielded a rebuild. Once each
operation had returned success, its new result was required to survive.
A direct block-write control lost acknowledged unflushed data but
retained the same data after an explicit flush. This tests power-loss
ordering on ext4 with a flush-honoring virtual device, not physical
hardware faults or APFS recovery.

### macOS ARM64 toolchain validation

At `5c21924e` with LLVM/LLD 22.1.8 and macOS SDK and deployment target 26.5,
Debug and Release each passed unfiltered CTest 2230/2230 and the root
`fern test` 7/7 without reruns. This included every fern-labeled CTest gate
(16/16), including `Fern.Bootstrap`, `Fern.SelfBuild`, and `Fern.Installed`.
The regular Debug build produced `fern.dSYM`.

The Debug installer and Release CMake components were staged into temporary
prefixes. After relocation, fern ran and the relocated compiler compiled and
ran `hello`. The installed `lib/` contained the runtime archive, the standard
modules, and their index. The backend still loaded LLD, Z3, and zstd from
Homebrew, so these checks do not establish standalone
[release packaging](../building.md#release-staging).

With `JOYEER_DSYMUTIL_EXECUTABLE` empty, that revision regenerated and ran
fern without a dSYM, but `Fern.SelfBuild`, `Fern.Installed`, and the default
Debug build of `moss.app` failed with `linker.missing-tool`.

On 2026-11-28, `513aeed179c565d82322dab2d920e029bdd58a65` was tested on a
native Apple M3 Pro (`Mac15,6`, macOS 27.0.1 build 26A434, no Rosetta) using
the Command Line Tools macOS 26.5 SDK and deployment target and Homebrew
LLVM and LLD 22.1.8. Both regular configurations passed the focused
`JoyeerCInterop.NamedLibrary` and `Fern.Plans` checks, followed by
`Fern.LocalDependencies`, `Fern.CompilerDiscovery`, and `Fern.Installed`.

A second run used the same host, SDK, and toolchain with the uncommitted
Mach-O fixes applied in isolated checkouts of `513aeed1`. Unfiltered
`scripts/validate.py` passed in all three configurations with the fixes,
without retries or skips:

| Configuration | CTest at `513aeed1` | CTest with fixes | Root `fern test` in both runs |
|---|---:|---:|---:|
| Debug | 2275/2284 | 2284/2284 | 7/7 |
| Release | 2274/2283 | 2283/2283 | 7/7 |
| Debug without `dsymutil` | 2272/2281 | 2281/2281 | 7/7 |

The same nine CTests failed in each run of the unmodified commit.
`JoyeerCInterop.NamedLibraryReservedSpellingAndCollision` failed to link:
Mach-O lowering turned `to_library` into `-lto_library`, which is also an
LLD option. Eight `RuntimeSystemProgramHasNoStdio_*` cases failed because
the verifier stripped all leading underscores. The fixes avoid conflicting
linker options, strip only the Mach-O prefix, and allow the memory primitive
`bzero` without allowing stdio. The passing runs do not establish acceptance
of `513aeed1` without the fixes.

The regular Debug build produced `fern.dSYM`. With
`JOYEER_DSYMUTIL_EXECUTABLE=` in an independent checkout, Debug produced no
dSYM and passed `Fern.Bootstrap`, `Fern.SelfBuild`, `Fern.Installed`, and
`Moss.Serve`, including the root workspace's `moss.app` build. Explicit
`-gfull` exited 1 with `linker.missing-tool` naming `dsymutil`. Three tests
that require `dsymutil` were not registered in that configuration.

On 2026-11-29, fresh isolated builds of committed `3f56094f` passed the
unfiltered validator on the same native ARM64 host:

| Configuration | CTest | Root `fern test` |
|---|---:|---:|
| Debug | 2298/2298 | 7/7 |
| Release | 2297/2297 | 7/7 |
| Debug without `dsymutil` | 2295/2295 | 7/7 |

These runs include `Fern.HostFailures`, `Fern.Installed`, and
`DebugInstallerRelocatesStandardLibrary`. `JoyeerCInterop.NamedLibrary` and
`Fern.Plans` also passed focused Debug and Release runs. The independent
no-`dsymutil` run built and ran fern and Moss, and explicit `-gfull` still
failed with `linker.missing-tool`. No CTest retries were needed.

The subsequent APFS/package-cache changes were verified in isolated copies of
the working tree based on `3f56094f`, not in that commit. The input snapshot
contained 920 files before this results entry was written. On the same host,
with LLVM/LLD 22.1.8 and SDK/deployment target 26.5, the unfiltered validator
passed without retries:

| Configuration | CTest | Root `fern test` |
|---|---:|---:|
| Debug | 2303/2303 | 7/7 |
| Release | 2302/2302 | 7/7 |
| Debug without `dsymutil` | 2300/2300 | 7/7 |

Two concurrent `fern run` processes previously hit `EPERM` when publishing
under `target/release/test.app`: launching one executable made macOS assess
the shared directory as an application bundle while its sibling was still
linking. Ordinary POSIX renames reproduced the failure under `.app` but not
under `.dir`. With the output directory named `test-app`, `Fern.LockedPackages`
passed 75 consecutive runs; `Fern.Workspace` also verified that case aliases
cannot share an output directory. In the independent no-`dsymutil` build,
`Fern.BuildCache` verified two fresh Debug builds without a cache record, and
explicit `-gfull` still failed with `linker.missing-tool`.
