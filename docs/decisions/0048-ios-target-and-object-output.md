# 0048: iOS Target Platform, `@platform(darwin)`, and Object Output

- Status: accepted (2026-12-06; `language-designer`, `type-system-reviewer`,
  and `ir-backend-reviewer` reviews addressed; verified on macOS ARM64 Debug)
- Spec: [§11.5 `@platform`](../../specs/11-annotations.md#115-platform),
  [§19 C Interoperation](../../specs/19-c-interop.md),
  and [Compiler Backend Implementation](../impl/backend.md)

## Context

[Plan 0018](../plan/0018-ios-ipados-ui-apps.md) targets iPhone and iPad
applications built with Joyeer and `lib/UI/`. Compiling Joyeer modules and
`JoyeerRuntime` for iOS and iPadOS from a macOS ARM64 host exposes three
toolchain and language gaps:

1. **`@platform` has no `ios` platform or Apple-shared group.**
   [§11.5](../../specs/11-annotations.md#115-platform) currently defines only
   `windows`, `linux`, `macos`, and `posix`. In `lib/Runtime/core/` and
   `lib/System/`, most macOS declarations (`mmap`, `os_unfair_lock`, `pthread`,
   `__error`, `_NSGetEnviron`, `kqueue`, descriptor I/O) are shared across all
   Apple Darwin operating systems, whereas a small subset (`posix_spawn` in
   `process_posix.joyeer`, `proc_pidpath` in `queries_posix.joyeer`) is
   macOS-only and unavailable or disallowed on iOS.
2. **Code generation hardcodes the host target triple.**
   `compiler/backend/backend.cpp`, `native_types.cpp`, and `native_host.cpp`
   call `llvm::sys::getDefaultTargetTriple()`, and macOS builds unconditionally
   stamp `macosx<deployment-target>`. There is no CLI or `joyeer-backend` C
   ABI option to emit `arm64-apple-ios` or `arm64-apple-ios-simulator` Mach-O
   objects.
3. **Object emission is restricted to authorized runtime modules.**
   `--emit-runtime-object` requires the named root module to be authorized via
   `--runtime-module` and suppresses `joyeer_main`. An iOS application's root
   module is ordinary Joyeer code (not authorized for `@c_extern`/`@c_export`)
   that must compile to a target `.o` object so Xcode can link it with
   `libJoyeerRuntime` and `libJoyeerUI` into a signed `.app` bundle.

Constraints from the project goals:
- Keep LLVM/Clang C++ types strictly behind the versioned `joyeer-backend` C
  ABI.
- Preserve least-privilege C interop authorization (§19.1): application code
  must not need `--runtime-module` just to emit an object file.
- Do not reimplement Xcode signing, `.app`/`.ipa` packaging, or iOS LLD linking
  inside the compiler.

## Options considered

### 1. Platform names in `@platform(...)`

1. **Add `ios` only; require `@platform(macos, ios)` everywhere.**
   - Simple grammar, but duplicates `macos, ios` across ~180 declarations in
     `lib/Runtime/core/` and `lib/System/`, and leaves no canonical name for
     shared Apple Darwin APIs (`libSystem`, Metal, CoreText).
2. **Add `ios` and the group `darwin` (`macos` + `ios`); keep `posix` as every
   non-Windows platform (`linux`, `macos`, `ios`).**
   - Consistent with [decision 0002](0002-platform-annotation.md) ("`posix` is
     defined as 'every non-Windows platform' so a new Unix-like target joins
     it").
   - Existing `@platform(windows)` + `@platform(posix)` pairs continue to cover
     `ios` cleanly without breakage.
   - Shared Darwin `libSystem`/Apple framework bindings use `@platform(darwin)`,
     while macOS-only APIs (`posix_spawn`, `proc_pidpath`, AppKit) stay
     `@platform(macos)` and iOS-only APIs (UIKit, `_NSGetExecutablePath` /
     process-unavailable stubs) use `@platform(ios)`.
3. **Exclude `ios` from `posix`.**
   - Rejected: breaks every existing `@platform(windows)` / `@platform(posix)`
     pair in `lib/Runtime/` and `lib/System/` (such as path separators,
     POSIX errno classification, `pthread`, and timespec math) even though iOS
     is POSIX-compatible for all of them.

### 2. Target selection (`--target`) and cross-compilation scope

1. **Require users to emit `--emit-llvm` and invoke external `clang -target`.**
   - Rejected: bypasses Joyeer's verified backend pipeline, `JOYEER_BACKEND_TEST_HOOKS`
     optimized debug-info verification, target-dependent C scalar ABI
     attributes (`signext`/`zeroext`), and `LC_BUILD_VERSION` generation.
2. **Add explicit `--target <triple>` to the compiler CLI and backend C ABI,
   initially admitting host triples plus `arm64-apple-ios[ver]` and
   `arm64-apple-ios[ver]-simulator` on macOS ARM64 hosts.**
   - Derives `TargetPlatform` automatically from the parsed triple so
     `@platform(...)`, C scalar ABI lowering, Mach-O COMDAT suppression,
     `joyeer_intrinsic_target_architecture`, and LLVM `TargetMachine` always
     agree on one target.
   - Rejects unsupported cross-targets and cross-target executable linking
     (`-o` for iOS) cleanly with `driver.unsupported-target-platform`.

### 3. Application object emission

1. **Relax `--emit-runtime-object` to accept unauthorized modules.**
   - Rejected: conflates two distinct contracts. Runtime objects deliberately
     suppress `joyeer_main`, internalize all Joyeer functions, and prune unused
     ownership helpers for minimal runtime archive members; application objects
     need `joyeer_main` (when `main` exists) so an external host such as an
     Xcode `AppDelegate` or C harness can enter the Joyeer program.
2. **Add `--emit-object <path>` (`OutputMode::object`).**
   - Works for any single-file or named module compilation without granting or
     requiring `--runtime-module`.
   - Emits a relocatable native object file (`.o` / `.obj`) for the selected
     target without invoking LLD.
   - Emits `joyeer_main` and `joyeer_main_uses_arguments` when the root module
     defines a valid Joyeer `main` (§3.2.6), and omits them cleanly when the
     root module has no `main` (for pure library/export objects).

## Decision

1. **`@platform` names and groups (§11.5).**
   - Add `ios` to the operating-system platform names (`windows`, `linux`,
     `macos`, `ios`), covering both iOS and iPadOS on device and simulator.
     Platform names select operating systems only; architectures and
     environments (such as the iOS Simulator) are not selectable.
   - Add the group `darwin`, selecting `macos` and `ios`.
   - Keep `posix` selecting every supported platform other than `windows`
     (`linux`, `macos`, `ios`).
   - Group names expand to their constituent platforms before overlap checking:
     `@platform(darwin)` overlaps `@platform(macos)`, `@platform(ios)`, and
     `@platform(posix)`.
   - All existing signature-matching, companion-annotation, and diagnostic rules
     in §11.5 apply identically; `platform.unknown-name` help text lists
     `windows, linux, macos, ios, darwin, or posix`.

2. **`--target <triple>` option, validation, and backend C ABI.**
   - Add `--target <triple>` to `joyeer`. Passing `--target` more than once is
     rejected with `driver.unsupported-target-platform`.
   - Canonical triple syntax: `<arch>-<vendor>-<os>[-<env>]` (parsed by
     normalized architecture, OS, version, and environment):
     - **Admitted architectures:** `x86_64` and `aarch64` / `arm64` only.
     - **Admitted OS / environment combinations:**
       - Windows (`TargetPlatform::windows`): `x86_64-<vendor>-windows-msvc`
         and `aarch64`/`arm64-<vendor>-windows-msvc` (`vendor` is `pc` or
         `unknown`).
       - Linux (`TargetPlatform::linux`): `x86_64-<vendor>-linux-gnu`,
         `x86_64-<vendor>-linux-musl`, `aarch64`/`arm64-<vendor>-linux-gnu`,
         and `aarch64`/`arm64-<vendor>-linux-musl` (`vendor` is `unknown` or
         `pc`).
       - macOS (`TargetPlatform::macos`): `x86_64-apple-macos[<ver>]`,
         `x86_64-apple-macosx[<ver>]`, `arm64`/`aarch64-apple-macos[<ver>]`,
         and `arm64`/`aarch64-apple-macosx[<ver>]`. Bare `darwin` triples (e.g.,
         `arm64-apple-darwin`) are explicitly rejected as ambiguous between
         macOS and iOS.
       - iOS (`TargetPlatform::ios`): `arm64`/`aarch64-apple-ios[<ver>]`
         (device) and `arm64`/`aarch64-apple-ios[<ver>]-simulator` (simulator).
         `x86_64-apple-ios*`, `-macabi` (Mac Catalyst), `tvos`, `watchos`,
         `xros`/`visionos`, and deployment versions `< 16.0` are explicitly
         rejected in both `validate` and codegen modes.
     - **Version parsing on `ios` / `macos` / `macosx`:** numeric dot-separated
       `major[.minor[.patch]]` components only; malformed suffixes (e.g.,
       `iosabc`, `ios0`, `ios17.`) are rejected with
       `driver.unsupported-target-platform`. On `ios`, an omitted version
       defaults to `17.0` (`arm64-apple-ios17.0` /
       `arm64-apple-ios17.0-simulator`), and a major-only version such as
       `ios17` normalizes to `17.0`. On `macos`/`macosx`, an omitted version
       uses the build's configured `JOYEER_MACOS_DEPLOYMENT_TARGET`.
   - **Host matching rule:** semantic equality on normalized `(arch,
     targetPlatform, environment)` against the host compiler's build target
     (not raw string comparison against `llvm::sys::getDefaultTargetTriple()`).
     On macOS ARM64, passing `arm64-apple-macos`, `aarch64-apple-macos`, or
     `arm64-apple-macosx14.0` matches the host; an explicit macOS version is
     honored on the Mach-O triple.
   - **Per-mode admissibility:**
     - `validate` mode: accepts all admitted triples above on any host and runs
       LLVM IR construction with that target triple so C scalar ABI and
       intrinsic rules are validated for the selected target.
     - `--emit-llvm`, `--emit-object`, `--emit-runtime-object`: accepts the
       matching host target on any host, plus `arm64-apple-ios*` (device and
       simulator) on a macOS ARM64 host. `--emit-llvm` preserves the existing
       portable-module convention (no `target triple = ...` header line;
       target-specific `@platform` selection, C scalar ABI attributes, COMDAT
       suppression, and `targetArchitecture` reflect `--target`).
     - `-o` (executable linking): host target only; any non-host target
       (including iOS) is rejected with `driver.unsupported-target-platform`.
   - **Debug info format follows target OS:** default debug format (`codeView`
     for `TargetPlatform::windows`, `dwarf` otherwise) and `-gcodeview`
     admissibility follow the resolved target platform rather than
     `#if defined(_WIN32)`.
   - **Backend C ABI (`compiler/backend/backend.h`):** append
     `const char* targetTriple` (NUL-terminated UTF-8; `NULL` or `""` selects
     the host default) to `JoyeerBackendModuleOptions` and
     `JoyeerBackendObjectOptions`, and `uint32_t internalizeFunctions` (`0`/`1`)
     to `JoyeerBackendModuleOptions`. No LLVM types cross the ABI.
   - **Backend target predicate (`compiler/backend/native_types.cpp`):**
     resolve `target` from `options.targetTriple` (or host default when empty)
     and admit C scalar ABI when:
     `supportedLinux || target.isMacOSX() || target.isWindowsMSVCEnvironment() || (target.isiOS() && !target.isMacCatalystEnvironment() && target.getArch() == llvm::Triple::aarch64)`.
   - **`compiler/backend/native_host.cpp`** uses the Builder's resolved target
     triple (never `getDefaultTargetTriple()`) for `targetArchitecture`,
     `systemCall`, and Mach-O COMDAT suppression.
   - **`compiler/backend/backend.cpp`** parses `options.targetTriple` when
     provided (never overwriting iOS triples with `macosx`) and emits PIC
     Mach-O objects for Darwin/iOS targets.

3. **General object emission (`--emit-object <path>`).**
   - Add `OutputMode::object` selected by `--emit-object <path>`.
   - **Output-mode mutual exclusion:** specifying more than one output flag
     across `-o`, `--emit-llvm`, `--emit-object`, `--emit-runtime-object`, and
     `--emit-asan-runtime-object` (including repeats of the same flag) is
     diagnosed with `driver.conflicting-output-modes`.
   - **Authorization orthogonality (§19.1):** `--emit-object` neither requires
     nor forbids `--runtime-module` (on the root module or dependencies such as
     `System` or `UI.PlatformHAL`).
   - **Whole-graph internal linkage:** `--emit-object` compiles the reachable
     Joyeer module graph into one relocatable object file (it does not define a
     separate-compilation Joyeer binary ABI, §19.7). All non-exported Joyeer
     functions (`joyeer_fn_<id>`) use `InternalLinkage` (enabling LLVM dead
     stripping and preventing symbol collisions when linking multiple objects),
     leaving externally visible only: `joyeer_main` and
     `joyeer_main_uses_arguments` (when a valid root `main` exists), explicit
     `@c_export` symbols (when authorized), and coalesced `linkonce_odr`
     runtime slots. Ownership helper emission matches executable mode
     (unreferenced `InternalLinkage` helpers are dead-stripped by LLVM).
   - **Entry-point validation and runtime entry contract:** if the root module
     declares any `main` function, full §3.2.6 / §12.2 validation runs
     (invalid signatures or duplicate `main` declarations are errors, never
     silently omitted). If no root `main` exists, `joyeer_main` and
     `joyeer_main_uses_arguments` are omitted cleanly (supporting pure
     `@c_export` library objects). `joyeer_main` / `joyeer_main_uses_arguments`
     remain an internal toolchain/runtime contract, not a public user C ABI: an
     iOS host enters a standard `func main()` application via the runtime's
     `joyeer_entry_run(argc, argv)` (from `libJoyeerRuntime-ios`'s
     `runtime-entry.o`, preserving stdout flushing and thread/allocation leak
     checks without linking C `main` from `entry_main.o`), or calls explicit
     `@c_export` entry points from an authorized bridge module.
   - **Link inputs:** `--emit-object` keeps input-overwrite protection
     (`protectInputs`) and rejects `--link-library`, `--link-lib`, and
     `--link-path` with `driver.native-library-error` because object emission
     does not invoke a linker.

## Consequences

- **Easier:**
  - `lib/Runtime/core/` and `lib/System/` share nearly all Apple `libSystem`
    declarations via `@platform(darwin)` without duplicating code.
  - A macOS ARM64 host builds `libJoyeerRuntime` and arbitrary pure-Joyeer UI
    applications into verified `iphoneos` and `iphonesimulator` Mach-O objects
    ready to link in Xcode.
  - Existing macOS, Windows, and Linux builds and `@platform(windows)` /
    `@platform(posix)` pairs remain source- and ABI-compatible.
- **Harder / trade-offs:**
  - `lib/System/process_posix.joyeer` and `lib/System/queries_posix.joyeer`
    must explicitly distinguish `@platform(macos)` vs `@platform(ios)` where
    iOS forbids `posix_spawn` or `proc_pidpath`.
  - Any future non-host architecture cross-compilation (e.g., x86-64 from
    ARM64) will require initializing additional LLVM backends beyond
    `InitializeNativeTarget()`; on macOS ARM64 -> iOS ARM64, the native AArch64
    LLVM target already covers both.
- **Diagnostics:**
  - Reuses existing stable diagnostic IDs: `platform.unknown-name`,
    `platform.overlapping-variants`, `driver.unsupported-target-platform`,
    `driver.native-library-error`, and `driver.output-file-error`.
  - Adds `driver.conflicting-output-modes` when more than one output mode flag
    (`-o`, `--emit-llvm`, `--emit-object`, `--emit-runtime-object`,
    `--emit-asan-runtime-object`) is given.
  - Invalid, duplicate, or malformed `--target` values report
    `driver.unsupported-target-platform` with actionable help listing supported
    targets.
- **Testing:**
  - Frontend unit tests for `@platform(ios)`, `@platform(darwin)`, `posix`
    overlap with `ios`/`darwin`, and `darwin` overlap with `macos`/`ios`.
  - Backend and driver tests verifying `--target arm64-apple-ios17.0` and
    `--target arm64-apple-ios17.0-simulator` with `--emit-llvm`,
    `--emit-object`, and `--emit-runtime-object`, inspecting the emitted Mach-O
    `LC_BUILD_VERSION` (`IOS` / `IOSSIMULATOR`) and `arm64` architecture.
  - Rejection tests for invalid triples, unsupported cross-targets, iOS with
    `-o`, and `iOS < 16.0`.

## Evidence

- Verified in-tree inspection of `lib/Runtime/core/{allocator,locks,streams,threads}.joyeer`
  and `lib/System/{cruntime,filesystem_posix,transactions_macos,network_posix,queries_posix,process_posix}.joyeer`:
  all runtime core Apple bindings (`mmap`, `munmap`, `os_unfair_lock_*`,
  `pthread_*`, `read`, `write`, `isatty`, `_exit`) are shared Darwin `libSystem`
  symbols, while only `posix_spawn`/`waitpid` and `proc_pidpath` are
  macOS-specific.
- Verified in `compiler/backend/native_types.cpp`: `cExtension` already uses
  `target.isOSDarwin()`, confirming narrow-integer ABI rules match between
  macOS ARM64 and iOS ARM64.
