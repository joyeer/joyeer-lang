# 0018: iOS and iPadOS UI applications

- Status: in progress (updated 2026-12-06; Phases 1–4 complete and verified on
  macOS ARM64 + iPhone/iPad Simulators + `iphoneos` ARM64; Phase 5 remains)
- Decisions: builds on
  [0002](../decisions/0002-platform-annotation.md) (`@platform` selection),
  [0008](../decisions/0008-runtime-core-build-shape.md) (Joyeer runtime archive),
  [0011](../decisions/0011-runtime-without-the-c-library.md) (runtime OS boundary),
  [0015](../decisions/0015-noncopyable-and-linear-types.md) (noncopyable `deinit`
  and linear task handles),
  [0017](../decisions/0017-runtime-thread-safety.md) (`os_unfair_lock` runtime
  thread safety),
  [0033](../decisions/0033-native-library-names.md) (native link inputs), and
  [0043](../decisions/0043-ui-platform-hal-and-scene-abi.md) (UI Platform HAL
  C ABI and `sokol_gfx` instanced GPU primitives). Shares Apple GPU/text
  infrastructure with [plan 0017](0017-desktop-ui-framework.md) Phase 4 (M4).
  Decision records produced:
  - [0048](../decisions/0048-ios-target-and-object-output.md) (accepted): iOS
    target platform (`@platform(ios)` / `@platform(darwin)`), `--target`
    cross-compilation, and `--emit-object` output.
  - [0049](../decisions/0049-mobile-ui-hal-and-host-driven-appdriver.md)
    (accepted): mobile `PlatformHAL` ABI extensions (Safe Area, touch,
    lifecycle) and steppable `AppDriver<S, A>` / iOS UIKit architecture.
- Spec: [§11.5 `@platform`](../../specs/11-annotations.md#115-platform),
  [§12 Modules](../../specs/12-modules.md),
  [§18 Portable Host Operations](../../specs/18-host.md),
  [§19 C Interoperation](../../specs/19-c-interop.md)

## Goal

Enable developers to build and ship real iPhone and iPad applications whose
application logic, state management, layout, text caching, and GPU-rendered UI
are written in Joyeer on top of `lib/UI/`. Rather than wrapping UIKit widgets
or reimplementing Xcode signing and App Store packaging in `fern`, Joyeer
compiles the application and `JoyeerRuntime` into iOS ARM64 static archives
(`iphoneos` and `iphonesimulator`) that link into a thin Xcode host shell
providing `UIApplicationMain`, `CAMetalLayer`, `CADisplayLink`, touch/keyboard
forwarding, and Apple signing/bundle packaging. The pure-Joyeer UI stack
(`Element<A>`, `Style`, `RetainedTree`, Flexbox, GPU Glyph Atlas, `Scene`, and
TEA) stays 100% shared across desktop and iOS/iPadOS, and the native Metal
renderer (`sokol_gfx`) and `CoreText` bridge are shared with macOS (Plan 0017
M4).

```text
[Xcode Host Shell (~150 LOC Obj-C/Swift)]
  UIApplicationDelegate, Info.plist, Entitlements, Signing, .ipa / Simulator
       |  links static archives (.a / .xcframework)
       v
[lib/UI/PlatformHAL/native/ (C / Obj-C)]
  ui_uikit.m       — UIWindow, CAMetalLayer, CADisplayLink, Touch, Safe Area,
                     UIKeyInput/IME, foreground/background lifecycle
  ui_sokol.c       — sokol_gfx (SOKOL_METAL) + MSL shaders (shared with macOS)
  ui_coretext.m    — CoreText + CoreGraphics shaping/raster (shared with macOS)
       ^  narrow poll/step C ABI + flat [UInt8] wire buffers (no C->Joyeer callbacks)
       |
[lib/UI/ (100% pure Joyeer, shared with desktop)]
  AppDriver<S, A>  — host-driven step() (desktop runApp wraps it in a loop)
  Element<A>, Style, RetainedTree, Memo, Flexbox, GlyphAtlas, Scene, AppTasks
       |
[Application code (pure Joyeer)]
  TEA State struct + Action enum + pure view(state:) + async Command<Action>
```

## Definition of done

- All compiler, `@platform`, runtime, and `PlatformHAL` contract changes have
  `accepted` decision records, `language-designer` review where language rules
  change, spec amendments, failing-first tests, implementation, and
  `type-system-reviewer` or `ir-backend-reviewer` sign-off per
  [AGENTS.md](../../AGENTS.md).
- On a macOS ARM64 host, the in-tree `joyeer` compiler cross-compiles Joyeer
  modules and `JoyeerRuntime` to `arm64-apple-ios` and
  `arm64-apple-ios-simulator` Mach-O objects/archives with verified
  `LC_BUILD_VERSION` platform tags (`IOS` / `IOSSIMULATOR`) and allowed
  `libSystem`-only runtime symbol imports.
- `lib/UI/` shares one `SOKOL_METAL` + `CoreText` implementation across macOS
  and iOS/iPadOS behind `UI.PlatformHAL`, with zero desktop regressions on
  existing `UI.*` tests.
- `lib/UI/app.joyeer` exposes a host-driven `AppDriver<S, A>` so desktop
  `runApp` retains 0%-CPU idle blocking while iOS drives frames from UIKit's
  `CFRunLoop` + on-demand `CADisplayLink` without blocking the main thread.
- An iPhone/iPad sample application (`example/ui-ios-todo/`, reusing the
  pure-Joyeer Todo/Settings views from `example/ui-m3-todo/`) builds via
  `xcodebuild`, launches on both iPhone and iPad Simulators (`xcrun simctl`),
  renders crisp Retina Latin/CJK text and rounded cards/shadows inside Safe
  Area insets, handles touch taps, kinetic `ScrollView` dragging, rotation and
  iPad Split View resizing, background/foreground Metal pause/resume, async
  `spawn` task wake-ups, and clean teardown with zero runtime allocation leaks.
- `xcodebuild` archive/compile succeeds for `iphoneos` (`arm64`) as well as
  `iphonesimulator` (`arm64`), and `scripts/validate.py` continues to pass in
  Debug and Release on supported host platforms.

## Current state

What exists today:

- **Pure-Joyeer UI stack (`lib/UI/`)**: Phases 0–3 of
  [plan 0017](0017-desktop-ui-framework.md) are implemented: declarative
  `Element<A>`, `@collect` trailing blocks, `Style` (`.Group`, `.Hover`,
  `.Transition`), `RetainedTree` reconciliation + `MemoCache`, SoA Flexbox
  (`lib/UI/layout.joyeer`), 2D Shelf GPU `GlyphAtlas` (`lib/UI/atlas.joyeer`),
  line-shaping cache (`lib/UI/text.joyeer`), `Scene` primitive packing, and
  TEA `Command<A>` / `AppTasks<A>` (`lib/UI/app.joyeer`).
- **Apple-compatible runtime foundation (`lib/Runtime/core/`)**: the runtime is
  written in Joyeer and on macOS links only `libSystem` (`mmap`/`munmap`,
  `os_unfair_lock`, `pthread`, descriptor I/O), whose primitives exist on iOS
  with matching semantics.
- **Portable LLVM IR pipeline**: `compiler/codegen/` builds a portable LLVM
  module before cloning it for target-specific code generation in
  `compiler/backend/backend.cpp`.

What is missing for iOS and iPadOS:

- **Target platform & cross-compilation**:
  - `compiler/frontend/platform.h` (`TargetPlatform`) only supports `windows`,
    `linux`, and `macos`; there is no `ios` platform or `darwin` group for
    shared Apple code in `lib/Runtime/` and `lib/System/`.
  - `compiler/backend/backend.cpp` initializes only the host native LLVM target
    and hardcodes `triple.setOSName("macosx" JOYEER_MACOS_DEPLOYMENT_TARGET)`
    on Apple hosts.
  - `compiler/backend/native_types.cpp` admits only `supportedLinux ||
    target.isMacOSX() || target.isWindowsMSVCEnvironment()` for C scalar ABI.
  - `compiler/driver/options.h` exposes `OutputMode::runtimeObject` only for
    authorized runtime units; there is no general object or static-archive
    output mode for user/application code linked by an external host (Xcode).
- **Apple GPU & text HAL**: `lib/UI/CMakeLists.txt` currently rejects non-Windows
  builds; `SOKOL_METAL` (`ui_sokol.c`) and `CoreText` (`ui_coretext.m`) are
  not yet implemented (scheduled in Plan 0017 M4).
- **Host-driven event loop**: `lib/UI/app.joyeer`'s `runApp` owns a blocking
  `while running { window.waitEvents(...); ... }` loop, which violates iOS's
  `UIApplicationMain` / `CFRunLoop` contract and triggers watchdog termination.
- **Mobile UI & HAL surface**: `PlatformHAL` lacks Safe Area insets, touch
  events, foreground/background lifecycle transitions (required to stop Metal
  GPU work in background), kinetic touch scrolling, soft keyboard /
  `TextField` integration, and an `Image` widget over `PolychromeSprite`.
- **iOS host networking/system services**: `System` currently implements only
  synchronous IPv4 literal TCP (no DNS, IPv6, or TLS/HTTPS).

## Todo

Each language, ABI, or toolchain rule follows the
[feature workflow](../decisions/README.md#workflow-for-a-user-visible-feature):
decision record, `language-designer` review (for language rules), spec
amendment, failing-first tests, implementation, and `type-system-reviewer` or
`ir-backend-reviewer` sign-off.

### Phase 1: Cross-compilation to iOS ARM64 and static archive output

- [x] **Design — Apple/iOS targets, `@platform(ios)` / `@platform(darwin)`, and
  object/library output.** Write a decision record specifying:
  1. `@platform(ios)` and the `@platform(darwin)` shorthand (`macos` + `ios`),
     and whether `posix` includes `ios`.
  2. Explicit compiler target triple and minimum deployment version flags (for
     example `--target arm64-apple-ios17.0` and
     `--target arm64-apple-ios17.0-simulator`) across the CLI and
     `joyeer-backend` C ABI without leaking LLVM types across the boundary.
  3. Object emission (`--emit-object`) for application modules linked into an
     external host (`UIApplicationMain`), entering through `joyeer_entry_run`
     (without linking C `main` from `entry_main.o`) or explicit authorized
     `@c_export` symbols, with internal linkage for non-exported Joyeer
     functions.
  Get `language-designer` review for `@platform` changes and amend
  [§11.5](../../specs/11-annotations.md#115-platform) and
  [§19](../../specs/19-c-interop.md).
  Evidence: [decision 0048](../decisions/0048-ios-target-and-object-output.md)
  approved by `language-designer` (all B1–B7 resolved); amended
  `specs/11-annotations.md` §11.5 and `specs/19-c-interop.md` §19.4.1 & §19.4.5.
- [x] **Frontend — Add `TargetPlatform::ios` and `darwin` group.** Update
  `compiler/frontend/platform.{h,cpp}` and `compiler/driver/options.h` with
  failing-first unit tests; migrate shared Apple runtime/system declarations in
  `lib/Runtime/core/{allocator,locks,streams,threads}.joyeer` and `lib/System/`
  from `@platform(macos)` to `@platform(darwin)` where semantics match, while
  keeping desktop-only process spawning (`System.runProcess` / `startProcess`)
  excluded on `ios`. Get `type-system-reviewer` review.
  Evidence: `CompilerPlatformTests` (`SelectsIosAndDarwinGroupVariants`,
  `RejectsDarwinAndIosOverlapsAndUnknownNames`), `CompilerModuleArgumentsTests`
  (`ParsesTargetTriplesAndNormalizesVersions`,
  `RejectsInvalidDuplicateOrUnsupportedTargets`,
  `SelectsDebugFormatByTargetRegardlessOfFlagOrder`); reviewed by
  `type-system-reviewer` (all High/Medium findings addressed).
- [x] **Backend — Explicit target triple and iOS Mach-O object generation.**
  Extend `JoyeerBackendModuleOptions` / `JoyeerBackendObjectOptions` in
  `compiler/backend/backend.h` with an optional target triple; update
  `compiler/backend/backend.cpp`, `native_types.cpp` (admitting Darwin/iOS
  AArch64 C scalar ABI), and `native_host.cpp` so a macOS ARM64 host emits
  valid `arm64-apple-ios` and `arm64-apple-ios-simulator` Mach-O objects (with
  matching DWARF debug info and `LC_BUILD_VERSION`). Add unit/object-inspection
  tests and get `ir-backend-reviewer` review.
  Evidence: `LLVMBackendTests` (`InternalizesNonExportedFunctionsForObjectOutput`,
  `RejectsInvalidInternalizeFlag`, `RejectsUnsupportedTargetTriples`,
  `EmitsIosAndSimulatorArm64MachOObjectsWithBuildVersion` verifying `MH_MAGIC_64`,
  `CPU_TYPE_ARM64`, `LC_BUILD_VERSION` `IOS`/`IOSSIMULATOR` `minos 17.0`, and
  non-empty DWARF `__debug_line` at `-O2 -gfull`), `BackendAbiTests`, and
  `E2EOptimizedDebugInfoIsVerified`; reviewed by `ir-backend-reviewer` (all
  High/Medium findings fixed).
- [x] **Runtime & CMake — Cross-build iOS `JoyeerRuntime` static archives.**
  Add opt-in CMake build rules (macOS host with Xcode iOS SDKs via `xcrun`) to
  compile `libJoyeerRuntime-ios.a` (`iphoneos`) and
  `libJoyeerRuntime-iossim.a` (`iphonesimulator`) from `lib/Runtime/core/`
  without `entry_main.joyeer`. Add an automated Mach-O symbol and
  `LC_BUILD_VERSION` verification gate confirming zero forbidden symbols and
  clean linking into a minimal C/Obj-C iOS Simulator test binary.
  Evidence: `JOYEER_BUILD_IOS_RUNTIME=ON` builds `JoyeerRuntimeIOS`
  (`libJoyeerRuntime-ios.a`, 230 KB) and `JoyeerRuntimeIOSSimulator`
  (`libJoyeerRuntime-iossim.a`, 230 KB) cleanly; verified linking `Foundation`
  + `System` + `JoyeerRuntime` with Xcode `iphoneos` and `iphonesimulator` SDKs.
- [x] **Application object/archive emission.** Implement the decided user
  object/static-archive output mode in `compiler/driver/` so an application
  depending on `UI` can be compiled into linkable iOS `.o`/`.a` artifacts
  cleanly without requiring a desktop executable link step.
  Evidence: `--emit-object <path>` (`OutputMode::object`) verified in
  `CompilerModuleArgumentsTests`, `LLVMBackendTests`, and `scripts/build_ios_app.py`.

### Phase 2: Shared Apple GPU (`SOKOL_METAL`) and text (`CoreText`) HAL

Coordinate with [plan 0017](0017-desktop-ui-framework.md) Phase 4 so macOS and
iOS share one Metal renderer and one CoreText engine under
`lib/UI/PlatformHAL/native/`.

- [x] **Metal renderer (`ui_sokol_metal.m`).** Add `SOKOL_METAL` compilation
  path with hand-written MSL shaders for all four instanced primitives (`Quad`,
  `Shadow`, `MonochromeSprite`, `PolychromeSprite`) matching
  [decision 0043](../decisions/0043-ui-platform-hal-and-scene-abi.md) byte
  layouts, premultiplied alpha blending, `ContentMask` clipping, and coalesced
  CPU shadow-buffer dirty-rect atlas uploads (`R8Unorm` and `BGRA8Unorm`).
  Guard frame submission cleanly when the drawable is unavailable or the app is
  backgrounded.
  Evidence: `lib/UI/PlatformHAL/native/ui_sokol_metal.m` verified on macOS
  (`UI.NativeOracle`, `UI.TestsDebug`, `UI.TestsOptimized`, `UI.Fern`) and on
  iPhone 17 Pro + iPad Pro 13-inch Simulators.
- [x] **CoreText text engine (`ui_coretext.m`).** Implement
  `joyeer_ui_text_create`, `destroy`, `resolve_font`, `shape_line`, and
  `rasterize_glyph` using `CTFont`, `CTLine`, `CTRun`, and alpha-only
  `CGBitmapContext` at physical DPI (`dpi_scale`), supporting system UI font
  resolution, weight/italic traits, and OS font fallback for mixed Latin/CJK
  clusters, shared identically between macOS and iOS/iPadOS.
  Evidence: `lib/UI/PlatformHAL/native/ui_coretext.m` verified by
  `UI.NativeOracle` (mixed Latin/CJK shaping & rasterization) and Retina CJK
  rendering on iPhone/iPad Simulators.
- [x] **Native oracle tests on macOS.** Enable `JOYEER_BUILD_UI=ON` on macOS
  in `lib/UI/CMakeLists.txt` and pass `UI.NativeOracle`, `UI.TestsDebug`,
  `UI.TestsOptimized`, and `UI.Fern` covering Metal primitive submission and
  CoreText Latin/CJK shaping + rasterization.
  Evidence: `ctest --preset macos-debug -R '^UI\.'` passes 4/4 on macOS ARM64
  with `-DJOYEER_BUILD_UI=ON`.

### Phase 3: Host-driven `AppDriver` and mobile `PlatformHAL` extensions

- [x] **Design — Mobile `PlatformHAL` ABI and `AppDriver`.** Write a decision
  record extending [decision 0043](../decisions/0043-ui-platform-hal-and-scene-abi.md)
  without breaking desktop callers (Safe Area query, mobile event kinds 13–19,
  steppable `AppDriver<S, A>`, and UIKit main-thread / Joyeer-thread
  synchronization preserving §19.6 zero-callback invariant).
  Evidence: [decision 0049](../decisions/0049-mobile-ui-hal-and-host-driven-appdriver.md)
  and updated [docs/impl/ui.md](../impl/ui.md).
- [x] **UI core — Split `AppDriver<S, A>` out of `runApp`.** Refactor
  `lib/UI/app.joyeer` into a steppable `AppDriver<S, A>` with `step(nowNs:)`,
  `needsAnimationFrame()`, `isRunning()`, and `shutdown()`. Keep `runApp` as a
  clean wrapper preserving desktop behavior and 0%-CPU idle waiting.
  Evidence: `lib/UI/app.joyeer` verified by `testMobileTouchKineticAndSafeArea`
  in `tests/lib/UI/main.joyeer` (`UI.TestsDebug`, `UI.TestsOptimized`, `UI.Fern`).
- [x] **UI core — Touch interaction, kinetic scrolling, and Safe Area styling.**
  Update `lib/UI/retained.joyeer`, `lib/UI/window.joyeer`, and
  `lib/UI/PlatformHAL/window.joyeer` with Safe Area layout shifting, 6 pt
  tap-vs-drag slop, and frame-rate-independent kinetic deceleration.
  Evidence: `testMobileTouchKineticAndSafeArea` passes in `UI.TestsDebug`,
  `UI.TestsOptimized`, and `UI.Fern`.

### Phase 4: UIKit PlatformHAL (`ui_uikit.m`) and Xcode iPhone/iPad sample app

- [x] **UIKit PlatformHAL (`lib/UI/PlatformHAL/native/ui_uikit.m`).** Implement
  the thin iOS/iPadOS native shim behind the `PlatformHAL` C ABI
  (`CAMetalLayer`, on-demand 60–120 Hz `CADisplayLink`, `UIResponder` touch
  forwarding, `safeAreaInsets` & `layoutSubviews` sync, background render-lock
  synchronization, and `joyeer_ui_window_wake_up` / `complete_task` wake-up).
  Evidence: `lib/UI/PlatformHAL/native/ui_uikit.m` compiled cleanly for both
  `iphonesimulator` (`arm64`) and `iphoneos` (`arm64`).
- [x] **iOS build packaging (`scripts/build_ios_app.py`).** Add a Python 3.9+
  standard-library build helper that cross-compiles `JoyeerRuntime`,
  `JoyeerUI` (UIKit + Metal + CoreText), and any pure-Joyeer UI app into
  `iphonesimulator` and `iphoneos` `.app` bundles.
  Evidence: `scripts/build_ios_app.py` built both
  `JoyeerTodo-iphonesimulator.app` and `JoyeerTodo-iphoneos.app`.
- [x] **First iPhone & iPad sample app (`example/ui-ios-todo/`).** Create a
  minimal 5-line iOS host shell (`ios/main.m` + `ios/Info.plist`) linking the
  pure-Joyeer Todo TEA application (`src/main.joyeer`, including CoreText
  Retina text and async `spawn` SHA-256 sync via `TaskReply`).
  Evidence: Installed and launched via `xcrun simctl` on iPhone 17 Pro (iOS
  26.5) and iPad Pro 13-inch M5 (iOS 26.5); stayed alive without crashes and
  captured Retina screenshots verifying crisp CoreText text, Metal SDF
  cards/buttons/checkboxes/badges, and Dynamic Island / Home Safe Area insets
  on both devices.
- [x] **Device target build verification.** Verify linking the sample app
  cleanly for `iphoneos` (`arm64-apple-ios17.0`).
  Evidence: `scripts/build_ios_app.py --sdk iphoneos --configuration release`
  produced `out/ios-todo/JoyeerTodo-iphoneos.app` with zero undefined symbols.

### Phase 5: Mobile production essentials (TextField, images, iPad ergonomics, and host services)

- [ ] **Soft keyboard, IME, and `TextField` integration.** Connect Plan 0017
  M4's `TextField` retained state to UIKit's `UIKeyInput`/`UITextInput`
  protocol, keyboard show/hide frame notifications (`UIKeyboardWillChangeFrame`),
  hardware keyboard input on iPad, and `UIPasteboard` clipboard copy/paste.
- [ ] **Images (`PolychromeSprite` + `ImageIO`).** Add a `PlatformHAL` image
  decoding helper (`CGImageSource` / `ImageIO` on Apple, WIC on Windows)
  uploading premultiplied `BGRA8` bitmaps to the existing `PolychromeSprite`
  atlas/texture path, and expose an `Image` element in `lib/UI/element.joyeer`.
- [ ] **iPad ergonomics.** Support iPad pointer/trackpad hover
  (`UIHoverGestureRecognizer`), trackpad two-finger scroll
  (`UIPanGestureRecognizer` with `allowedScrollTypesMask`), and external
  keyboard shortcuts (`UIKeyCommand` / `pressesBegan`).
- [ ] **Optional native host service bridge pattern.** Document and verify a
  minimal C-ABI bridge example for iOS system capabilities not yet in Joyeer's
  standard library (specifically HTTPS via `URLSession` and sandboxed app
  documents/caches directory lookup), delivering results asynchronously back
  into Joyeer's `Command<Action>` / `TaskReply`.

## Open questions

None currently open. Settled in [decision 0048](../decisions/0048-ios-target-and-object-output.md)
and [decision 0049](../decisions/0049-mobile-ui-hal-and-host-driven-appdriver.md):
- `@platform(posix)` includes `ios`; `@platform(darwin)` covers `macos` + `ios`.
- `--emit-object` emits a single relocatable `.o` with internalized `joyeer_fn_*`,
  leaving archiving/signing to `ar` / Xcode.
- On iOS, UIKit runs on thread 0 and `joyeer_entry_run` + `AppDriver<S, A>` run
  on a dedicated Joyeer thread synchronized via ring buffer, `pthread_cond_t`,
  and render mutex (preserving zero C-to-Joyeer callbacks and linear `AppTasks`).
- Minimum iOS/iPadOS deployment target is `16.0` (defaulting to `17.0`).

## Out of scope

- Wrapping native UIKit or SwiftUI views (`UIButton`, `UITableView`, SwiftUI
  view bridges) inside Joyeer's `Element<A>` tree.
- Reimplementing Xcode project generation, Apple code signing, provisioning
  profiles, `.ipa` archiving, or App Store upload inside `fern`.
- General Objective-C or Swift FFI / runtime reflection in the Joyeer language.
- Legacy 32-bit iOS (`armv7`) or Intel iOS Simulator (`x86_64-apple-ios-simulator`)
  targets; target modern `arm64-apple-ios` and `arm64-apple-ios-simulator`
  first.
- Cross-compiling iOS binaries from Windows or Linux hosts (Apple's iOS SDK and
  Simulator require macOS + Xcode).
- Android, watchOS, tvOS, visionOS, and Web/WASM targets in this plan.
- Full native TLS/HTTP client implementation in Joyeer's standard library
  (tracked separately; iOS apps can bridge `URLSession` through the thin host
  shell in Phase 5).

## Progress log

- 2026-12-06: Completed Phases 1–4 on branch `ios-ipados-ui-apps`:
  - Phase 1: Accepted [decision 0048](../decisions/0048-ios-target-and-object-output.md)
    (`language-designer`, `type-system-reviewer`, and `ir-backend-reviewer`
    reviews addressed); implemented `@platform(ios)`/`@platform(darwin)`,
    `--target` (`arm64-apple-ios`, `arm64-apple-ios-simulator`), `--emit-object`,
    `lib/Runtime/` + `lib/System/` Darwin migrations, and
    `JOYEER_BUILD_IOS_RUNTIME` static archives (`libJoyeerRuntime-ios.a` &
    `libJoyeerRuntime-iossim.a`).
  - Phase 2: Implemented shared Apple `SOKOL_METAL` (`ui_sokol_metal.m`),
    `CoreText` (`ui_coretext.m`), and macOS `AppKit` (`ui_macos.m`); enabled
    `JOYEER_BUILD_UI=ON` on macOS and passed `UI.NativeOracle`,
    `UI.TestsDebug`, `UI.TestsOptimized`, and `UI.Fern` (4/4).
  - Phase 3: Accepted [decision 0049](../decisions/0049-mobile-ui-hal-and-host-driven-appdriver.md);
    added `joyeer_ui_window_safe_area`, mobile events (13–19), Safe Area
    layout shifting, touch tap-vs-drag slop + kinetic scrolling, and steppable
    `AppDriver<S, A>` with headless tests in `tests/lib/UI/main.joyeer`.
  - Phase 4: Implemented `ui_uikit.m`, `scripts/build_ios_app.py`, and
    `example/ui-ios-todo/`; built cleanly for both `iphonesimulator` (`arm64`)
    and `iphoneos` (`arm64`) and verified live Retina Metal + CoreText
    rendering on iPhone 17 Pro and iPad Pro 13-inch Simulators.
- 2026-12-06: Drafted initial 5-phase plan for building iPhone and iPad UI
  applications in Joyeer on top of `lib/UI/`, coordinating shared Metal and
  CoreText work with [plan 0017](0017-desktop-ui-framework.md) Phase 4 (M4).
