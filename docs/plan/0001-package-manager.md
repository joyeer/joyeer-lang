# 0001: Joyeer Package Manager

- Status: in progress (updated 2026-11-29)
- Decisions: [0034](../decisions/0034-fern-local-dependency-identity.md),
  [0035](../decisions/0035-fern-compiler-discovery.md) (macOS Fern gates passed;
  committed full validation remains pending),
  [0036](../decisions/0036-fern-remote-package-locking.md) and
  [0037](../decisions/0037-fern-cache-publication.md) (Linux implementation)
- Spec: [§12](../../specs/12-modules.md), [§18](../../specs/18-host.md)

## Goal

fern grows from workspace builds to external local modules, rebuild avoidance and remote packages, and
the toolchain passes native platform and release gates.

## Definition of done

- Phases P4, P6 and P7 meet their exit criteria below.
- Every claimed platform has recorded native validation.
- The release gates pass for the supported platforms.

## Current state

Current behavior and validation evidence are in [fern](../impl/fern.md), including
[macOS ARM64 toolchain validation](../impl/fern.md#macos-arm64-toolchain-validation).

| Phase | Deliverables and exit criteria |
|---|---|
| P4: External local modules | Path dependencies outside workspace members; bounded recursive loading and dedup; reject cycles and conflicting logical identities; no remote access |
| P6: Rebuild avoidance | Whole-module fingerprints, concurrent publication/cache checks, anchored `clean`; changed inputs invalidate, corrupt entries miss, deletion never follows links outside owned outputs |
| P7: Remote packages | Git/registry resolution, lockfiles, offline/frozen modes, integrity and publishing policy; pinned inputs, diagnosed interrupted fetches and conflicts |

P6 and P7 are independent later workstreams. A registry need not wait for incrementality; workspaces
need not fetch remote packages.

New APIs must not present lexical path checks as confinement. Stay aligned with
[supported features](../impl/supported-features.md), the [compiler input contract](../impl/backend.md#2-cli)
and [host operations](../../specs/18-host.md).

## Todo

### Host contracts

- [x] Filesystem identity (needed by P4): identified bounded reads and directory
  identities pass the Windows ARM64 and Linux AArch64 `Fern.LocalDependencies` gate.
- [x] Same-filesystem publication of a completed regular file without a
  copy/delete fallback. `E2EPortableFilesystem*` passes on both ARM64 hosts;
  `System.ConcurrentFilePublication` checks complete-file visibility with
  independent publishers on WSL AArch64. The Windows regression also
  checks that unsupported path namespaces are rejected for both operands.
  This is not a durability guarantee.
- [x] Linux descriptor-relative traversal, advisory writer coordination, and
  single-file publication with file and directory flushes. On WSL2 AArch64,
  concurrent no-replace publishers left exactly one complete winner and
  preserved the loser's stage; `Fern.Clean` rejected links and lock contention.
- [ ] Complete the P6/P7 publication contract: whole-entry publication and
  crash-interruption checks on Linux beyond the tested process interruption;
  durable publication, coordination, and
  anchored cleanup on Windows and macOS. Portable `replaceFile` is not a
  fallback for these guarantees. Native Windows and macOS implementations
  still need their own filesystem contracts and failure tests.
- [x] Compiler discovery: implement executable-location, sibling and `PATH` lookup
  with explicit overrides. `Fern.CompilerDiscovery` and relocated `Fern.Installed`
  passed on Windows ARM64 and Linux AArch64 (WSL2); see [decision 0035](../decisions/0035-fern-compiler-discovery.md).
- [x] Run `Fern.CompilerDiscovery` and `Fern.Installed` on macOS ARM64.
  Both passed in Debug and Release at `513aeed1`.
- [x] Dependency visibility for this plan: keep visibility across the supplied
  closure, not a strict direct-import allowlist. `Fern.LocalDependencies`
  checks an import of a transitive module; fern does not parse source text.

### P4: external local modules

The [identity contract](../decisions/0034-fern-local-dependency-identity.md)
deduplicates physical manifests and their source roots. Logical module names are unique
across the closure, and local paths are mutable rather than locked.

- [x] Record the proposed identity and alias rules in
  [decision 0034](../decisions/0034-fern-local-dependency-identity.md).
- [x] Path dependencies outside workspace members, with bounded loading and dedup.
  `Fern.LocalDependencies` builds and runs a transitive closure from another cwd
  on Windows ARM64 and Linux AArch64 (WSL2).
- [x] Reject cycles and conflicting logical identities. The same fixture covers
  directory aliases, hard-linked manifests with different source bases, and a
  graph exceeding the total module limit.
- [x] Run `Fern.LocalDependencies` in macOS ARM64 Debug and Release.
  Both passed at `513aeed1`.

### P6: rebuild avoidance

A whole-target cache, not compiler incremental compilation. Fingerprint inputs: source bytes, manifests
and resolution graph, compiler/backend/runtime/SDK identity, profile and options, target. Linux
supports an explicit seal; automatic reuse still needs complete native input evidence.

- [x] Add an incremental SHA-256 primitive that hashes arbitrary bytes without
  materializing the entire input at once. `FoundationTests` passes the one-shot,
  padding and chunking vectors on Windows ARM64 and WSL2 Linux AArch64 at `-O0` and `-O2`.
- [x] Record the proposed input, publication, and cleanup contract in
  [decision 0037](../decisions/0037-fern-cache-publication.md).
- [x] Compiler-reported source paths and exact parsed bytes, including
  resolved standard modules. `Fern.Plans` checks byte-exact CRLF and excludes
  unimported standard modules and embedded preludes.
- [x] Opt-in Linux whole-target cache for a sealed toolchain: explicit
  compiler/backend/runtime/stdlib/SDK identities, manifest and source
  digests, validated compiler source receipts, and complete executable
  publication. `Fern.BuildCache` verifies hits, source/manifest/toolchain
  invalidation, concurrent publication, corruption, and failed rebuilds.
- [ ] Automatically derive and verify native linker/SDK input identities for
  unsealed toolchains, including selected providers and loader inputs. The
  source receipt alone must not enable automatic reuse. The native linker
  contract must record the bytes consumed and the lookup inputs that decide
  the provider, not only the names passed to the linker.
- [ ] Portable cache publication and inventory: Windows PDB and macOS dSYM
  completeness, corruption behavior, and crash/concurrency evidence.
- [x] Anchored `clean` on supported Linux filesystems: `Fern.Clean` checks
  scope, lock contention, links, legacy outputs, and interrupted cleanup.
- [ ] Anchored `clean` on Windows and macOS; no unanchored fallback.

### P7: remote packages

- [x] Record a remote identity, lock, and integrity proposal for review:
  [decision 0036](../decisions/0036-fern-remote-package-locking.md).
- [x] Specify version semantics, source identity, digest and lockfile framing,
  credential and archive policy, offline/frozen semantics, and interrupted
  publication in [decision 0036](../decisions/0036-fern-remote-package-locking.md).
- [x] Linux Git and registry resolution, source-only validation, and durable
  lockfile replacement. `Fern.LockedPackages` checks competing lock updates,
  interrupted acquisition, portable path collisions and immutable digests;
  `Fern.PackageTransportHttps` checks actual local Git and registry HTTPS.
- [x] Linux offline and frozen modes: matching graph, verified cache, offline
  misses without transport, and exact frozen fetches without lock changes.
- [ ] Enable and verify Git/registry, lock publication, and offline/frozen
  behavior on Windows and macOS after their anchored host contracts exist.

### Native platform validation

For each additional or unrecorded platform, with `BUILD_TESTING`, `JOYEER_BUILD_FERN` and
`JOYEER_BUILD_UNITTESTS` on, using the [full-platform validator](../building.md#full-platform-validation):
fresh Debug and Release builds and unfiltered CTest; the [fern acceptance gates](../../tests/fern/CMakeLists.txt)
(another platform's or a tool-only run does not count); POSIX FIFO and device rejection, signal
termination and execute-permission failures, keeping legacy `readFile` behavior; macOS bootstrap with
and without `dsymutil`, dSYM byproducts, self-build and second-stage run; separate install components
and relocated compiler, backend and runtime lookup with the
[local Debug installer](../building.md#local-debug-installation). Record provenance and results in the
implementation notes, not here.

- [x] macOS ARM64 with `dsymutil`. Evidence: [full Debug and Release validation and relocated
  installations](../impl/fern.md#macos-arm64-toolchain-validation) at `5c21924e`.
- [x] Windows ARM64 and Linux AArch64 (WSL2) passed the full Debug and Release validator,
  host-failure regressions, install component inventories, and relocated workflows.
  Evidence: [toolchain layout validation](../building.md#toolchain-library-layout)
  at `a362c88`.
- [x] The local Debug installer stages the bundled standard modules;
  `DebugInstallerRelocatesStandardLibrary` installs into a fresh prefix, moves it,
  and compiles and runs a `System` import. Passed on both ARM64 hosts.
- [x] Verify the macOS Debug workflow without `dsymutil`. At `513aeed1`,
  `Fern.Bootstrap`, `Fern.SelfBuild`, `Fern.Installed`, `Moss.Serve`, and root
  `fern test` passed with `--define JOYEER_DSYMUTIL_EXECUTABLE=` in an independent
  checkout. Explicit `-gfull` exited 1 with `linker.missing-tool` naming `dsymutil`.
- [ ] Pass the full macOS ARM64 validator on a committed revision in Debug and
  Release and in a separate Debug run without `dsymutil`. Blocked: the Mach-O
  fixes are committed at `9dd339d`, but no native run of that committed tree
  has been recorded; see the
  [macOS validation evidence](../impl/fern.md#macos-arm64-toolchain-validation).
- [ ] Standalone Homebrew dependency packaging. Blocked: the installed backend still links
  external Homebrew libraries; [local relocation](../building.md#release-staging) does not
  establish a standalone distribution.
- [ ] Remaining native workflow evidence: confirm the x86-64 fern host-failure and
  installer evidence against the existing full Debug/Release runs. The
  available `5d75dad` records are aggregate counts, not case-level logs;
  `DebugInstallerRelocatesStandardLibrary` was added later at `9dd339d`.

Intel and universal macOS builds are not claimed targets; CMake explicitly rejects them.

### Release gates

Readiness requires the native gates above and [release staging](../building.md#release-staging), not a
version string. Local native runs count; CI runners are not required. Release scripting uses
standard-library Python 3.9+, never required to build or run Joyeer.

- [x] Stage a production Linux ARM64 Release with product-only components,
  explicit notices, and a hashed inventory. Relocated fern, compiler, Moss and
  Foundation smoke tests passed; see [Release staging](../building.md#release-staging).
- [x] Repeat staging and relocation on Linux AArch64 and Windows ARM64.
  Two stages per host produced identical inventories; the relocated compiler,
  fern and Moss ran. The staging inventory is an exact file allowlist.
- [ ] Third-party license and notice assembly for LLVM/LLD and platform libraries before binary
  redistribution. `scripts/stage_release.py` assembles an explicitly audited
  notice set and records a per-file digest; platform-specific notice content
  and redistribution terms still require review.
- [ ] Per-platform audit of SDK and runtime dependencies and product inventory; exclude test SDKs and
  LLVM tools; verify relocation. Local ARM64 component inventories and relocation pass;
  the audit must still cover the complete release product and all target dependencies.
- [ ] Verify repeatable release staging on macOS ARM64 and the supported x86-64 hosts.

## Open questions

None beyond the design items in each phase.

## Out of scope

Streaming, process capture, cancellation and timeouts, and Unicode-aware diagnostics are separately
scoped, not prerequisites.

## Progress log

- 2026-11-29: Implemented Linux exact Git/registry resolution, `fern lock`,
  offline/frozen modes, durable package cache publication, and the opt-in
  sealed-toolchain build cache. [Linux native validation](../impl/fern.md#linux-package-and-cache-validation)
  and repeated relocated Release staging passed. Other hosts still fail closed for those
  features. Automatic native input discovery and native portability and
  redistribution gates stay open.
- 2026-11-29: Added provisional Linux anchored operations, durable
  single-file publication, and `fern clean` for marked generations.
  Verified source input receipts, retained transitive import visibility,
  specified the P7 v1 wire protocol, and repeated strict product-only release
  staging and relocation on both available ARM64 hosts. Recorded
  [ARM64 validation evidence](../impl/fern.md#standard-library-adoption-validation).
  Native input tracking, cache reuse, remote acquisition, portable cleanup,
  and the remaining platform and redistribution gates stay open.
- 2026-11-28: Accepted native link inputs in [decision 0033](../decisions/0033-native-library-names.md)
  after the final patched checkout passed Debug, Release, and independent
  Debug without `dsymutil`. The committed-revision validation item in this
  plan remains open.
- 2026-11-28: Reran the full macOS ARM64 validator with the Mach-O fixes applied
  to `513aeed1`. Debug, Release, and independent Debug without `dsymutil`
  passed CTest and root `fern test`. Committed acceptance remains pending.
- 2026-11-28: Verified macOS ARM64 compiler discovery, relocated installs, local
  dependencies, and the Debug workflow without `dsymutil` at `513aeed1`. The full
  validator remains blocked by the same nine CTest failures in all three runs.
- 2026-11-28: Dropped CI runner provisioning as a release prerequisite.
  Repeatable native release staging and platform validation remain required.
- 2026-11-28: Added the shared SHA-256 primitive for cache and remote content
  fingerprints and added a same-filesystem file replacement primitive.
  Recorded the P6 publication proposal. Added a Release
  staging helper with explicit notices and a hashed inventory. Staged and
  relocated a production Linux ARM64 build; dependency redistribution remains open.
- 2026-11-28: Added compiler discovery and verified precedence, PATH filtering,
  relative and symlink overrides, empty selections, and relocation on the available
  ARM64 hosts. Implemented the macOS Debug fallback and its acceptance checks;
  native macOS execution remains open. Recorded the P7 remote-locking proposal;
  no remote acquisition or lockfile code was added.
- 2026-11-28: Implemented P4 host identities and local source dependencies;
  verified aliases, cycles, bounds, and an actual linked app on Windows ARM64
  and WSL2 Linux AArch64. Native macOS acceptance remains open.
- 2026-11-28: Recorded Windows ARM64 and Linux AArch64 full-suite, native host-failure,
  and relocation evidence. Fixed the Debug installer omitting `StandardLibrary` and
  added a relocated `System` import check. Recorded the proposed P4 identity rules;
  dependency implementation, publication, and distribution work remains open.
- 2026-11-26: Verified macOS ARM64 with `dsymutil` and relocated installs at `5c21924e`.
  Split out the failing no-`dsymutil` Debug workflow, confirmed the Homebrew dependency
  blocker, and removed the unsupported Intel macOS target from acceptance.
- 2026-11-22: `System` now supplies the environment and current-directory queries needed for
  compiler discovery. Executable-location lookup and discovery policy remain open.

- 2026-11-12: converted to the plan template; macOS ARM64 validation was already recorded and is checked.
