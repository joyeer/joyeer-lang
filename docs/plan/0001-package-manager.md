# 0001: Joyeer Package Manager

- Status: blocked (updated 2026-11-29)
- Decisions: [0034](../decisions/0034-fern-local-dependency-identity.md),
  [0035](../decisions/0035-fern-compiler-discovery.md),
  [0036](../decisions/0036-fern-remote-package-locking.md) and
  [0037](../decisions/0037-fern-cache-publication.md)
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
[macOS ARM64 toolchain validation](../impl/fern.md#macos-arm64-toolchain-validation)
and [Windows ARM64 package and cache validation](../impl/fern.md#windows-arm64-package-and-cache-validation).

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
- [x] macOS local APFS descriptor-relative operations, writer coordination,
  and staged file and directory flushes. `System.ConcurrentFilePublication`
  verified no-replace arbitration and rejected a linked stage; `Fern.Clean`
  and `Fern.LockedPackages` checked contention.
- [x] Windows local NTFS handle-relative operations, writer coordination,
  and staged file and directory flushes. On Windows ARM64,
  `System.ConcurrentFilePublication` checks no-replace arbitration, file
  replacement, and junction rejection; `Fern.Clean` checks contention,
  scope, and recovery of retired generations.
- [ ] Verify whole-entry recovery after lost writes on Windows NTFS.
  Blocked: no isolated NTFS block-replay or power-loss fixture is available.
  The ARM64 publication test verifies native flushes, not storage-fault recovery.
- [x] Verify whole-entry recovery after lost writes on Linux ext4.
  A disposable QEMU guest replayed 56 block-level crash cuts for lock
  creation, lock replacement, and sealed cache publication. See
  [ext4 recovery](../impl/fern.md#linux-ext4-storage-fault-recovery).
- [ ] Verify whole-entry recovery after lost writes on macOS APFS.
  Blocked: no isolated APFS storage-fault environment is available.
  Process interruption does not establish recovery after lost writes.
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
and resolution graph, compiler/backend/runtime/SDK identity, profile and options, target.
Linux, macOS, and Windows support an explicit seal; automatic reuse still needs
complete native input evidence.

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
  unsealed toolchains, including selected providers and loader inputs.
  Blocked on complete input and lookup evidence from the linker and loader. The
  source receipt alone must not enable automatic reuse. The native linker
  contract must record the bytes consumed and the lookup inputs that decide
  the provider, not only the names passed to the linker. The bundled
  LLD entry point does not provide that unified receipt; see the verified
  [provider-change counterexample](../decisions/0037-fern-cache-publication.md#implemented-input-boundary).
- [x] Opt-in macOS sealed-toolchain cache. `Fern.BuildCache` verifies Release
  hits, concurrent writers, and executable corruption, and checks all Debug
  dSYM files against a fresh build. A truncated inventory or missing DWARF
  blob rebuilds rather than hitting an incomplete entry.
- [x] Windows executable/PDB inventory and publication. On Windows ARM64,
  `Fern.BuildCache` verifies concurrent builds, executable corruption,
  incomplete records, and byte-identical PDB restoration after a missing blob.
- [x] Anchored `clean` on supported Linux filesystems: `Fern.Clean` checks
  scope, lock contention, links, legacy outputs, and interrupted cleanup.
- [x] Anchored macOS `clean`; `Fern.Clean` rejects unknown dSYM entries and
  links, preserves unowned files, and resumes interrupted cleanup.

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
- [x] Enable Git/registry resolution, lock publication, and offline/frozen
  behavior on macOS with the same digest and source-only checks.
  `Fern.LockedPackages` passed 75 consecutive native runs after the
  [module output directory fix](../impl/fern.md#4-paths-execution-and-bootstrap);
  the relocated `Fern.PackageTransportHttps` fixture also passed.
- [x] Verify Windows Git/registry resolution, lock publication, and
  offline/frozen behavior with an explicit transport. On Windows ARM64,
  `Fern.LockedPackages` checks competing writers, interrupted acquisition,
  integrity failures, and exact frozen fetches without lock changes.
- [x] Ship the Windows HTTPS companion and verify it after relocation.
  `Fern.PackageTransportHttps` fetches an exact Git object ID and a registry
  archive over loopback HTTPS, rejects redirects, and exercises offline reuse
  without further requests.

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
- [x] Repeat Windows ARM64 Debug and Release native validation after the NTFS
  and HTTPS changes. Both passed the full validator and the case-level Fern
  gates; see [Windows ARM64 validation](../impl/fern.md#windows-arm64-package-and-cache-validation).
- [x] Validate the updated tree in a separate Linux AArch64 QEMU guest.
  Debug and Release passed the full validator and the relocated workflows,
  including the Debug installer. See the
  [Linux package and cache validation](../impl/fern.md#linux-package-and-cache-validation).
- [x] Rerun the full Linux AArch64 validator with the shared package and
  cache changes from the Windows port. Both builds passed without retries;
  see [Linux package and cache validation](../impl/fern.md#linux-package-and-cache-validation).
- [x] The local Debug installer stages the bundled standard modules;
  `DebugInstallerRelocatesStandardLibrary` installs into a fresh prefix, moves it,
  and compiles and runs a `System` import. Passed on both ARM64 hosts.
- [x] Verify the macOS Debug workflow without `dsymutil`. At `513aeed1`,
  `Fern.Bootstrap`, `Fern.SelfBuild`, `Fern.Installed`, `Moss.Serve`, and root
  `fern test` passed with `--define JOYEER_DSYMUTIL_EXECUTABLE=` in an independent
  checkout. Explicit `-gfull` exited 1 with `linker.missing-tool` naming `dsymutil`.
- [x] Pass the full macOS ARM64 validator on a committed revision in Debug and
  Release and in a separate Debug run without `dsymutil`. All three passed at
  `3f56094f`; see the
  [macOS validation evidence](../impl/fern.md#macos-arm64-toolchain-validation).
- [ ] Rerun macOS ARM64 Debug and Release validation after sharing the
  artifact inventory code with Windows. Blocked: a native macOS host was
  not available for this iteration; the earlier validation predates this code.
- [x] Stage the macOS ARM64 Homebrew dependency closure without external
  Homebrew loader dependencies. The relocated compiler's dyld trace loaded
  all five audited libraries from the stage; see
  [Release staging](../building.md#release-staging).
- [ ] Record case-level x86-64 Fern host-failure and relocated installer
  evidence in Debug and Release. The available
  [historic runs](../building.md#toolchain-library-layout) have aggregate counts
  and predate the relocated Debug installer test. Blocked: no native
  x86-64 validation host with the required toolchain is available.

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
- [x] Assemble exact notices for the macOS ARM64 staged LLVM/LLD, Z3, and zstd
  payloads. Both stages preserve the original notice bytes in their hashed
  inventories.
- [x] Audit the Linux AArch64 production build's ELF closure, native link
  inputs, installed notices, and product inventory on Ubuntu under QEMU.
  Two identical stages passed relocation and HTTPS/offline checks; see
  [Release staging](../building.md#release-staging).
- [x] Audit the macOS ARM64 production inventory, loaded Mach-O closure,
  and actual SDK stub and runtime archive bytes in a relocated link. No
  platform SDK or SDK tools are staged.
- [ ] Approve the required notices and redistribution terms for all release
  dependencies, including platform SDK and runtime dependencies. Blocked:
  the technical audit does not constitute a redistribution approval.
- [x] Audit the Windows ARM64 production inventory, native COFF inputs, and
  relocated HTTPS and offline workflows; see
  [Release staging](../building.md#release-staging). No SDKs, test tools, or
  HTTPS clients were shipped.
- [ ] Audit SDK and runtime dependencies and the product inventory on the
  supported x86-64 hosts. The Linux, macOS, and Windows ARM64 technical
  audits passed. Blocked on native x86-64 build and staging evidence.
- [x] Verify repeatable release staging on macOS ARM64. Two stages produced
  identical 52-file inventories; the relocated toolchain acquired a registry
  fixture over HTTPS and ran it offline.
- [ ] Verify repeatable release staging on the supported x86-64 hosts.
  Blocked: no native x86-64 execution environment or case-level stage evidence.

## Open questions

None beyond the design items in each phase.

## Out of scope

Streaming, process capture, cancellation and timeouts, and Unicode-aware diagnostics are separately
scoped, not prerequisites.

## Progress log

- 2026-11-29: Used the configured Windows ARM64 MSVC/LLVM 22.1.8 toolchain
  to verify anchored NTFS publication and cleanup, source receipts, sealed
  EXE/PDB cache reuse, locked packages, and the relocated HTTPS companion.
  Windows and WSL2 Linux ARM64 passed the full Debug and Release validator.
  Repeated Windows Release staging and inspected actual COFF link inputs.
  Storage-fault recovery, automatic native input receipts, native x86-64
  evidence, and redistribution approval remain open.
- 2026-11-29: Confirmed signed-in PowerShell access to the Parallels
  Windows ARM64 guest and verified Git and Python. Native Windows
  implementation and validation still need a configured developer toolchain.
- 2026-11-29: Audited the QEMU Linux and native macOS ARM64 production
  packages, and verified Linux ext4 recovery at 56 block-level crash cuts.
  Reproduced a native provider change that leaves the source receipt
  unchanged, so automatic reuse remains disabled. APFS recovery, Windows
  implementation and audit, native x86-64 runs, and redistribution approval
  stay open.
- 2026-11-29: Verified the updated working tree on Ubuntu AArch64 under QEMU
  with LLVM 22.1.8. Both full validator runs passed without skips or retries,
  including the package, cache, host-failure, and relocation gates. This
  adds Linux evidence independent of WSL2; the remaining platform, recovery,
  and release gates stay open.
- 2026-11-29: Verified the committed macOS ARM64 baseline and enabled APFS
  publication, anchored cleanup, locked packages, and sealed build reuse with
  complete dSYMs. Fixed the concurrent macOS `.app` generation race.
  The [updated working tree](../impl/fern.md#macos-arm64-toolchain-validation)
  passed all three validator configurations without retries. Verified
  reproducible, relocated production staging without Homebrew loader
  dependencies. Windows implementation/native acceptance,
  x86-64 evidence, storage-fault recovery, automatic native input receipts,
  and redistribution review stay open.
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
