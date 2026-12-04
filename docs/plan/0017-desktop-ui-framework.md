# 0017: Desktop UI framework

- Status: in progress (updated 2026-12-04)
- Decisions: builds on
  [0015](../decisions/0015-noncopyable-and-linear-types.md) (noncopyable
  `deinit` resource owners),
  [0020](../decisions/0020-function-values.md) (function values),
  [0021](../decisions/0021-protocols-and-generic-functions.md) and
  [0022](../decisions/0022-generic-types-and-layout-intrinsics.md) (generics
  and protocols),
  [0031](../decisions/0031-equatable.md) (`Equatable` derivation),
  [0033](../decisions/0033-native-library-names.md) (logical native libraries),
  [0038](../decisions/0038-scoped-native-memory.md) (scoped native memory), and
  [0039](../decisions/0039-non-escaping-views.md) (proposed views). Shares
  language prerequisites with
  [plan 0014](0014-systems-language-readiness.md). Records and contracts
  produced by this plan:
  [0041](../decisions/0041-numeric-float-integer-conversions.md) (`Int <->
  Float/Double` conversions, accepted & implemented),
  [0042](../decisions/0042-trailing-collection-blocks.md) (expected-type
  generic inference and `@collect` trailing blocks, proposed),
  [0043](../decisions/0043-ui-platform-hal-and-scene-abi.md) (Platform HAL C
  ABI, generational handles, and `sokol_gfx` instanced GPU primitive layouts,
  accepted & implemented for M0), and the subsystem specification
  [impl/ui.md](../impl/ui.md). Remaining decision records to draft: default
  parameter values and GUI linker options.
- Spec: [§3.2](../../specs/03-declarations.md#32-functions),
  [§5.2](../../specs/05-expressions.md#52-arithmetic-comparison-logical-bitwise),
  [§5.11](../../specs/05-expressions.md#511-closures),
  [§5.12](../../specs/05-expressions.md#512-nil-coalescing-),
  [§19](../../specs/19-c-interop.md),
  [§20](../../specs/20-protocols.md),
  [Appendix A](../../specs/appendix-a-reserved.md)

## Goal

Build a modern, GPU-rendered desktop UI framework in Joyeer that delivers a
declarative SwiftUI/React-like authoring experience without ARC, garbage
collection, or reference types. The architecture combines:

- **Unidirectional data flow (Elm / TEA) with pure-function components**:
  business state lives in plain `struct`s, interactions flow through typed
  `enum` actions (`update(state: inout State, action: Action)`), and views are
  pure functions (`view(state: State): Element<Action>`).
- **React-like typed style lists**: strongly typed `styles: [Style]` arrays
  (including `.Group`, `.Hover`, and `.Transition`) paired with thin semantic
  containers (`View`, `VStack`, `HStack`).
- **Xilem-style dual-tree architecture**: lightweight value `Element<A>` trees
  reconciled against a flat, framework-managed retained arena (`NodeId`-indexed)
  that owns ephemeral widget state (focus, scroll offsets, text caret, hover
  transitions) and supports `Equatable`-backed `Memo` subtree skipping.
- **Pure-Joyeer streamlined Flexbox layout engine**: flat SoA arena
  (`styles`, `firstChild`, `nextSibling`, `results`) with leaf measurement
  callbacks and DPI pixel rounding.
- **GPUI-style GPU rendering and native text shaping**: an optional staged
  module under `lib/UI/` (built like `lib/Compression/`, gated by a CMake
  option so non-UI programs never link UI/graphics libraries) with a thin
  native platform shim using **`sokol_gfx`** (pinned via CMake `FetchContent`,
  backed by D3D11 on Windows, Metal on macOS, and OpenGL/Vulkan on Linux) for
  GPU rendering, paired with our own thin native window/event loop (Win32 /
  AppKit / Wayland-X11 for Per-Monitor DPI, 0%-CPU on-demand wake-up, and IME)
  and native text shaping (DirectWrite / CoreText / HarfBuzz+FreeType). Renders
  a small instanced primitive set (`Quad`, `Shadow`, `MonochromeSprite`,
  `PolychromeSprite`, with per-primitive `ContentMask` clipping) backed by a
  pure-Joyeer GPU Glyph Atlas.

```text
[Application code]  Pure-function components + TEA (State struct + Action enum)
       |            styles: [Style] + Element<Action> value tree
       v
[lib/UI (Joyeer)]   Reconcile -> Retained Arena (ephemeral state, focus, Memo)
       |            Pure-Joyeer Flexbox (flat SoA arena) -> Scene DrawList
       |            Pure-Joyeer GPU Glyph Atlas (Shelf/Skyline packing + cache)
       v            Flat [UInt8] buffers + scalar C ABI (poll events, submit frame)
[lib/UI/native (C)] Native window/events + sokol_gfx (D3D11/Metal/GL) + DirectWrite/CoreText
```

Language and toolchain additions are staged strictly by milestone so each phase
produces a runnable, verifiable desktop artifact rather than blocking on the
entire language roadmap up front.

## Definition of done

- All language and toolchain prerequisites introduced by this plan have
  `accepted` decision records, `language-designer` review, spec amendments,
  failing-first tests, implementation, and `type-system-reviewer` or
  `ir-backend-reviewer` sign-off per [AGENTS.md](../../AGENTS.md).
- A Windows desktop demo opens a Per-Monitor DPI-aware window, runs an
  event-driven loop (idle when quiescent, wakeable from background tasks),
  renders instanced `Quad`, `Shadow`, and `MonochromeSprite` primitives via GPU,
  and closes cleanly with zero runtime allocation leaks.
- The pure-Joyeer Flexbox engine passes a headless `fern test` suite covering
  row/column flow, gaps, padding/margin, `Auto`/`Px`/`Percent`, min/max
  clamping, `FlexGrow`/`FlexShrink`, alignment, `Absolute` positioning, text
  measurement, and DPI pixel rounding.
- The native text pipeline shapes mixed-script (including CJK) UTF-8 strings via
  DirectWrite (and later CoreText), caches glyphs in the pure-Joyeer GPU Atlas,
  and renders crisp text at 100% and high-DPI scales.
- Interactive sample applications (Counter, async file viewer using `spawn` +
  `Command<Action>`, Todo list with `TextField` and keyed scrolling, and a
  multi-section settings app) build and run with the declarative component
  surface (`View(styles: [...]) { ... }`).
- Cross-platform linking supports Windows GUI subsystem output and macOS system
  frameworks, and `scripts/validate.py` passes in Debug and Release on supported
  platforms for every compiler/toolchain change.

## Current state

What exists today (see [supported-features.md](../impl/supported-features.md)):

- **Ready foundations**: value semantics with deterministic `deinit`
  noncopyable resource owners; `protocol`s, generic top-level functions, generic
  `struct`/`enum` types, and derived `Equatable`; `@platform(windows, linux,
  macos, posix)` selection; authorized C interop (`@c_extern`, `@c_export`,
  `pointer:` `[UInt8]` buffers, memory intrinsics); `fern` `native-bindings`,
  `native-libraries`, and per-platform `[native.<os>] libs` (as used by
  [Compression](../impl/compression.md)); `spawn`, `Channel`, and
  `System.monotonicNanoseconds`.

What is missing for the UI framework:

- **Language gaps (not in plan 0014)**:
  - Explicit `Int <-> Float/Double` conversions (`as` currently supports integer
    conversions only).
  - Generic function type-argument inference from expected return types (needed
    for `Text(value: "Count")` and contextual `.Increment` inside
    `Element<CounterAction>`).
  - Function parameter default values (present in
    [§3.2](../../specs/03-declarations.md#32-functions) grammar, not implemented).
  - Trailing block syntax (`f(...) { ... }`, reserved in
    [Appendix A](../../specs/appendix-a-reserved.md)) and minimal list-collection
    block desugaring (`@collect`) for declarative child lists with `if`/`match`/
    `for`.
- **Language gaps (shared with [plan 0014](0014-systems-language-readiness.md))**:
  - `??` nil-coalescing operator (0014 Phase 3).
  - `Hashable` + hashed `Dict` replacing linear scans (0014 Phase 2).
  - Non-escaping views `StringView` / `Span<T>` (decision 0039, 0014 Phase 2).
  - Non-escaping closures (0014 Phase 3), string interpolation (0014 Phase 3),
    generic methods (0014 Phase 3), and rvalue `consume` elision (0014 Phase 3).
- **Toolchain gaps**:
  - Windows linking hardcodes `/SUBSYSTEM:CONSOLE` in
    [compiler/codegen/linker.cpp](../../compiler/codegen/linker.cpp).
  - macOS linking translates `--link-lib` to `-l<name>` and does not support
    `-framework <Name>`.
- **UI runtime/library**: Phase 0 (M0) Windows Platform HAL (`UI.PlatformHAL`),
  pure-Joyeer `UI` primitives/scene/window facade, `sokol_gfx` (`SOKOL_D3D11`)
  instanced `Quad` + `Shadow` renderer, automated C/Joyeer tests, and
  `example/ui-m0-demo/` are implemented behind `-DJOYEER_BUILD_UI=ON`. Native
  text shaping (DirectWrite), GPU Glyph Atlas, pure-Joyeer Flexbox, retained
  arena, and macOS/Linux backends remain for M1–M4.

## Todo

Each language or toolchain rule follows the
[feature workflow](../decisions/README.md#workflow-for-a-user-visible-feature):
decision record, `language-designer` review, spec amendment, failing tests,
implementation, and area reviewer sign-off.

### Phase 0 (M0): First GPU window and core primitives (Windows)

- [x] **Language — `Int <-> Float/Double` explicit conversions.** Write a
  decision record specifying `as` (and `as?` if needed) between integer and
  floating-point types, including NaN, infinity, and out-of-range trap/rounding
  rules; get `language-designer` review and amend
  [§5.2](../../specs/05-expressions.md#52-arithmetic-comparison-logical-bitwise).
  Evidence: [decision 0041](../decisions/0041-numeric-float-integer-conversions.md)
  approved by `language-designer` after resolving B1–B5 and R1–R4; amended
  `specs/01-lexical.md` §1.4, `specs/03-declarations.md` §3.1.1,
  `specs/05-expressions.md` §5.1 & §5.2.1, `specs/appendix-a-reserved.md`, and
  `specs/appendix-c-grammar.md`.
- [x] Implement `Int <-> Float/Double` conversions across frontend, Joyeer IR,
  and LLVM backend with failing-first unit and e2e tests (`-O0` and `-O2`); get
  `type-system-reviewer` and `ir-backend-reviewer` reviews.
  Evidence: `TypeCheckingTest.AcceptsNumericFloatConversions`,
  `TypeCheckingTest.RejectsWrappingCastOnFloatsWithTargetedHelp`,
  `IRModelTest.VerifiesNumericFloatConversionsAndFits`,
  `IRLoweringTest.{EvaluatesNumericFloatConstantConversions,RejectsInvalidFloatConstantConversions,LowersTotalTryConversionsWithoutFitsCheck}`,
  `E2EFloatConversionsO0..O3`, `E2EFloatConversionNaNO0..O3`,
  `E2EFloatConversionOverflowO0..O3`,
  `E2EFloatConversionNegativeUnsignedO0..O3`, and
  `DiagnosticsRejectsDeferred.non_numeric_cast` all pass on Windows ARM64
  Debug; reviewed by `type-system-reviewer` and `ir-backend-reviewer`.
  (Unrelated pre-existing `Fern.Installed` failure due to `Benchmark` inventory
  and Release/other-OS full validation remain outside this step.)
- [x] **UI design — Platform HAL & Scene ABI.** Write a decision record defining
  the poll-based window C ABI, event wire layout, wake-up contract, and
  instanced GPU primitive layouts (`Quad`, `Shadow`, `MonochromeSprite`,
  `PolychromeSprite`, embedded `ContentMask`).
  Evidence: [decision 0043](../decisions/0043-ui-platform-hal-and-scene-abi.md),
  synced in [docs/impl/ui.md](../impl/ui.md), [docs/README.md](../README.md),
  and [docs/building.md](../building.md).
- [x] **Platform HAL — `lib/UI/` skeleton, `sokol_gfx` pin, and Win32 window/event queue.**
  Add optional `lib/UI/` (gated by `JOYEER_BUILD_UI`, staged like
  `lib/Compression/`, pinning `sokol` via CMake `FetchContent` with third-party
  license staging). Implement the thin native Win32 window + DXGI/D3D11
  swapchain wrapper providing Per-Monitor DPI awareness, ring-buffered event
  polling (no C callbacks into Joyeer), `windowWakeUp`, and deterministic
  cleanup; wrap it in a noncopyable Joyeer `Window` struct with `deinit`.
  Evidence: `lib/UI/CMakeLists.txt` (pinning `floooh/sokol` commit
  `53d67d8a17025a75110f77acc805bfbba05e8e80`), `lib/UI/PlatformHAL/native/ui_win32.c`,
  `lib/UI/PlatformHAL/{wire,window,scene}.joyeer`, and `lib/UI/{primitives,window,scene}.joyeer`;
  verified `StageReleaseScriptTests` and `DebugInstallerRelocatesStandardLibrary`
  with both `JOYEER_BUILD_UI=OFF` and `JOYEER_BUILD_UI=ON`, plus `UI.NativeOracle`,
  `UI.TestsDebug`, `UI.TestsOptimized`, and `UI.Fern` on Windows ARM64 Debug.
- [x] **Platform HAL — `sokol_gfx` renderer (`Quad` + `Shadow`).** Implement
  the `sokol_gfx` (`SOKOL_D3D11` on Windows) pipeline, swapchain resize
  handling, and hand-written instanced shaders (HLSL on Windows, avoiding any
  build-time `sokol-shdc` dependency) for rounded anti-aliased `Quad` (fill,
  border, `ContentMask`) and analytical rounded `Shadow`; drive submission from
  a Joyeer `Scene` packing `[UInt8]` instance buffers.
  Evidence: `lib/UI/PlatformHAL/native/ui_sokol.c` (`SOKOL_D3D11`, transient
  per-instance vertex buffers, hand-written HLSL `vs_4_0`/`ps_4_0` shaders for
  `Quad` SDF fill/border/`ContentMask` and analytical Gaussian `Shadow`) and
  `lib/UI/scene.joyeer`; verified by `UI.NativeOracle`, `UI.TestsDebug`,
  `UI.TestsOptimized`, and `UI.Fern` on Windows ARM64 Debug.
- [x] **M0 verification demo.** Build and manually verify a Windows GPU demo
  rendering rounded cards and shadows with hover highlight, DPI scaling, resize,
  idle CPU near 0%, and clean close.
  Evidence: `example/ui-m0-demo/` built in Debug (`-O0 -gfull`) and Release
  (`-O2 -g0`) via `fern build --manifest-path example/ui-m0-demo/project.toml`;
  launched `ui-m0-demo.exe` on Windows ARM64 (`HWND` created, `0.00 ms` idle
  CPU delta across 1.5 s wait, clean `WM_CLOSE` exit with status `0` and zero
  runtime allocation leaks). Interactive visual/hover/resize check ready for
  user inspection via `fern run`.

### Phase 1 (M1): Native text shaping, GPU Glyph Atlas, and pure-Joyeer Flexbox

- [x] **Language — Expected-return-type generic inference.** Write a decision
  record extending generic function call inference to use the expected result
  type (mirroring generic struct construction), get `language-designer` review,
  amend [§20.4.1](../../specs/20-protocols.md), implement with failing-first
  tests, and get `type-system-reviewer` review.
  Evidence: [decision 0044](../decisions/0044-expected-return-type-generic-inference.md)
  approved by `language-designer` (B1–B5, S1–S5 resolved); amended `specs/20-protocols.md`
  (§20.4.1, §20.8, §20.12.1, §20.13.2) and `docs/decisions/0042-trailing-collection-blocks.md`;
  implemented in `compiler/frontend/typechecking/{builder.h,inference.cpp,calls.cpp,expressions.cpp,statements.cpp}`;
  reviewed by `type-system-reviewer` (all 5 findings fixed); verified by
  `TypeCheckingTest.ExpectedReturnType*` and `E2EExpectedReturnInferenceO0..O3`.
- [x] **Language — Function parameter default values.** Write a decision record
  settling evaluation order, scope, and generic/protocol interaction for
  [§3.2](../../specs/03-declarations.md#32-functions) parameter defaults; get
  `language-designer` review, implement with failing-first tests, and get
  `type-system-reviewer` review.
  Evidence: [decision 0045](../decisions/0045-function-parameter-default-values.md)
  approved by `language-designer` (B1–B8, S1–S4 resolved); amended `specs/03-declarations.md`
  §3.2.5; implemented across parser, name resolution, type checking (effective
  visibility, cycle detection, disallowed forms), semantic analysis, and
  interleaved declaration-order IR lowering (`calls.cpp`, `functions.cpp`,
  `emission.cpp`, `debuginfo.cpp`); reviewed by `type-system-reviewer` and
  `ir-backend-reviewer` (all critical/high/medium findings fixed); verified by
  `NameResolutionTest.DefaultParameterExpressions*`,
  `TypeCheckingTest.FunctionParameterDefaultValues*`,
  `CInteropTest.RejectsDefaultParameterValuesOnNativeBindings`,
  `SemanticAnalysisTest.NilCoalescingConditionalConsumeAndNeverDefaultControlFlow`,
  and `E2EDefaultParametersO0..O3`.
- [x] **Language — `??` nil-coalescing operator.** Track completion via
  [plan 0014](0014-systems-language-readiness.md) Phase 3 (needed heavily for
  optional layout constraints).
  Evidence: `language-designer` reviewed §5.12/§8.5 edge cases; amended
  `specs/05-expressions.md` §5.12 and `specs/appendix-c-grammar.md`; implemented
  in lexer, parser, type checking (`checkCoalesce`), semantic analysis, and
  IR lowering (`lowerCoalesce`); reviewed by `type-system-reviewer` and
  `ir-backend-reviewer`; verified by `LexerTest.ScansNilCoalescingOperator`,
  `TypeCheckingTest.NilCoalescing*`, `SemanticAnalysisTest.NilCoalescing*`,
  and `E2ENilCoalescingO0..O3`.
- [x] **Platform HAL — DirectWrite text bridge.** Implement the 2-function C/C++
  text shim (`shape_line` returning glyph IDs, positions, UTF-8 clusters, and
  line metrics; `rasterize_glyph` returning 8-bit grayscale bitmaps at physical
  pixel size).
  Evidence: `lib/UI/PlatformHAL/native/ui_dwrite.cpp` (generational slot table,
  `IDWriteFactory2` + `IDWriteFontFallback` mixed Latin/CJK shaping,
  `IDWriteGlyphRunAnalysis` physical-DPI grayscale rasterization, `#pragma comment(lib, "dwrite.lib")`),
  `lib/UI/PlatformHAL/text.joyeer`; verified by `UI.NativeOracle`, `UI.TestsDebug`,
  `UI.TestsOptimized`, and `UI.Fern`.
- [x] **UI core — Pure-Joyeer GPU Glyph Atlas + `MonochromeSprite`.** Implement
  a 2D Shelf/Skyline packer and line-shaping cache in pure Joyeer backing an
  `R8_UNORM` `sokol_gfx` texture (`SG_PIXELFORMAT_R8`); add the
  `MonochromeSprite` shader/pass to the `sokol_gfx` renderer (plus
  `PolychromeSprite` hook for future images/color emoji).
  Evidence: `lib/UI/PlatformHAL/native/ui_sokol.c` (D3D11 `UpdateSubresource`
  sub-rect atlas upload, `MonochromeSprite` + `PolychromeSprite` HLSL pipelines),
  `lib/UI/PlatformHAL/scene.joyeer`, `lib/UI/{atlas,text,scene,primitives}.joyeer`
  (2048×2048 2D Shelf packer with 1px gutters, deterministic reset eviction,
  line shaping cache); verified by `UI.NativeOracle`, `UI.TestsDebug`,
  `UI.TestsOptimized`, and `UI.Fern`.
- [x] **UI core — Pure-Joyeer streamlined Flexbox engine.** Implement the flat
  SoA `LayoutTree` (`styles`, `firstChild`, `nextSibling`, `results`) supporting
  `Row`/`Column`, `Gap`, `Padding`/`Margin`, `Auto`/`Px`/`Percent`, `Min`/`Max`,
  `FlexGrow`/`FlexShrink`/`FlexBasis`, `JustifyContent`, `AlignItems`/
  `AlignSelf`, `Absolute` positioning, leaf measure callbacks, and DPI pixel
  rounding.
  Evidence: `lib/UI/layout.joyeer` (`LayoutTree`, `FlexStyle`, `Inset`,
  `LayoutMeasurer` protocol, `computeLayout<M>`, `computeLayoutSimple`, all 5
  layout passes with physical pixel edge rounding).
- [x] **Flexbox unit tests & M1 demo.** Add a comprehensive headless `fern test`
  suite for the Flexbox engine and a Windows demo rendering a responsive
  sidebar + card layout with crisp mixed Latin/CJK text.
  Evidence: `tests/lib/UI/main.joyeer` (Flexbox, Shelf atlas, and DirectWrite +
  GPU text tests passing under `UI.TestsDebug`, `UI.TestsOptimized`, and
  `UI.Fern`) and `example/ui-m1-demo/` (built in Debug and Release via `fern build`;
  launched `ui-m1-demo.exe` on Windows ARM64: `HWND` created, `0.00 ms` idle
  CPU delta across 1.5 s wait, clean `WM_CLOSE` exit with status `0` and zero
  runtime allocation leaks).

### Phase 2 (M2): Unidirectional data flow, Retained Arena, and interactive controls

- [ ] **Language — `Hashable` + hashed `Dict` and `StringView`/`Span<T>`.**
  Track completion via [plan 0014](0014-systems-language-readiness.md) Phase 2
  (required for O(1) atlas/layout/retained-node lookups and zero-copy text/draw
  slicing; M2 UI code already uses `Dict` keys so upgrading `Dict` in Plan 0014
  Phase 2 gives O(1) lookups with no UI API changes).
- [x] **UI core — `Element<A>` and React-style `styles: [Style]`.** Define the
  declarative element tree, `Style` enum (including `.Group([Style])`,
  `.Hover([Style])`, `.Transition(ms:)`), and core pure-function primitives
  (`View`, `VStack`, `HStack`, `Text`, `Button`, `Checkbox`, `ScrollView`).
  Evidence: `lib/UI/style.joyeer` (`FontWeight`, `Style` enum, `ResolvedStyle`,
  `resolveStyles`, `evaluateHoverStyle`) and `lib/UI/element.joyeer` (`Element<A>`,
  `ElementKind<A>`, `View`, `VStack`, `HStack`, `Text`, `Button`, `Checkbox`,
  `ScrollView`); verified by `UI.TestsDebug`, `UI.TestsOptimized`, and `UI.Fern`.
- [x] **UI core — Xilem-style Retained Arena, reconciliation, and `Memo`.**
  Implement persistent node reconciliation keyed by structural path and
  explicit `.id`/`.key`, storing scroll offsets, focus state, and 120fps hover
  interpolation in the arena; add `Memo` backed by derived `Equatable`.
  Evidence: `lib/UI/retained.joyeer` (`RetainedTree`, structural + `key:`
  `reconcile` preserving `scrollOffsetY`/`hoverProgress`/`focused` across
  keyed reorders and pruning stale keys, `MemoCache<K: Equatable & Copyable, A>`
  + `memo`, `stepTransitions`, `layoutRetainedTree`, `paintRetainedTree`);
  verified by `testStylesAndTransitions` and `testReconcileMemoAndHitTest` in
  `tests/lib/UI/main.joyeer`.
- [x] **UI core — Hit testing, event dispatch, and async `Command<Action>`.**
  Implement reverse-paint-order clipped hit testing, TEA `runApp` loop, and
  `Command<Action>` bridging `spawn` + `Channel` + `windowWakeUp`.
  Evidence: `lib/UI/retained.joyeer` (`hitTest`, `updateHover`, `scrollAt`),
  `lib/UI/PlatformHAL/native/ui_win32.c` (`joyeer_ui_window_complete_task` /
  `joyeer_ui_window_poll_completed_task` / `joyeer_ui_monotonic_ns`),
  `lib/UI/app.joyeer` (`Command<A>`, `TaskReply<A>`, linear `AppTasks<A>`,
  `openTaskReply`, `runApp`); verified by `UI.NativeOracle` and
  `testAsyncCommandTasks` in `tests/lib/UI/main.joyeer`.
- [x] **M2 verification demos.** Build and verify an interactive Counter and an
  async file viewer (background file read via `System.readFileUtf8` without
  blocking the UI thread), plus headless `fern test` coverage for reconcile and
  hit-test logic.
  Evidence: `example/ui-m2-counter/` and `example/ui-m2-file-viewer/` built in
  Debug and Release via `fern build`; both launched on Windows ARM64 (`HWND`
  created, `0.00 ms` idle CPU delta across 1.5 s wait, clean `WM_CLOSE` exit
  with status `0` and zero runtime leaks); headless & async tests pass under
  `UI.TestsDebug`, `UI.TestsOptimized`, and `UI.Fern`.

### Phase 3 (M3): Declarative SwiftUI + React authoring ergonomics

- [ ] **Language — Non-escaping closures.** Track completion via
  [plan 0014](0014-systems-language-readiness.md) Phase 3 (stack-allocated,
  zero-ARC borrowed captures).
- [x] **Language — Trailing block syntax and minimal `@collect` blocks.** Write
  a decision record specifying `f(...) { ... }` trailing blocks and a single,
  transparent collection-block desugaring (collecting element expressions across
  straight-line statements, `if`/`else`, `match`, and `for` into `[T]`, without
  general `@resultBuilder` overloading); get `language-designer` review, amend
  the spec, implement with failing-first tests, and get `type-system-reviewer`
  and `ir-backend-reviewer` reviews.
  Evidence: [decision 0042](../decisions/0042-trailing-collection-blocks.md)
  accepted; specs §3.2.8, §5.6.2, §11, §20.2–20.4.1, Appendix A/C amended;
  verified by `CompilerParserTests` (81/81), `CompilerNameResolutionTests` (69/69),
  `CompilerTypeCheckingTests` (313/313), `CompilerSemanticAnalysisTests` (171/171),
  `IRModelTests` (72/72), `IRLoweringTests` (125/125), `RuntimeCoreObjectSymbols`,
  and `E2ECollectBlocksO0..O3` on Windows ARM64 Debug; reviewed by
  `language-designer`, `type-system-reviewer`, and `ir-backend-reviewer`.
- [ ] **Language — Value-capturing escaping closures for parameterized events.**
  Track completion via [plan 0014](0014-systems-language-readiness.md) Phase 3
  ("escaping closures that take ownership of their captures"), ensuring
  non-capturing closures such as `{ text in .DraftChanged(text) }` lower to a
  zero-allocation static function pointer and capturing closures such as
  `{ text in .EditTitle(id: item.id, text: text) }` own captured values without
  ARC. Do not add a separate enum-case-constructor-as-function-value rule.
- [x] **Language — String interpolation and rvalue `consume` elision** (generic
  methods remain tracked via [plan 0014](0014-systems-language-readiness.md)
  Phase 3; `UI.mapAction` provides top-level action lifting until generic methods
  land).
  Evidence: [decision 0046](../decisions/0046-string-interpolation.md)
  (`"\(expr)"`, §1.7 & §5.13, `E2EStringInterpolationO0..O3`,
  `RuntimeCoreObjectSymbols`) and
  [decision 0047](../decisions/0047-rvalue-consume-elision.md) (rvalue `consume`
  elision, §4.3, `RvalueConsumeElisionForArgumentsAndReceivers`) accepted and
  reviewed by `language-designer`, `type-system-reviewer`, and
  `ir-backend-reviewer`.
- [x] **UI ergonomics migration & M3 demos.** Upgrade container components to
  trailing `@collect` blocks and build Todo and multi-tab Settings apps to audit
  AI authoring reliability and human review clarity.
  Evidence: `lib/UI/element.joyeer` (`@collect` on `View`, `VStack`, `HStack`,
  `ScrollView`, plus `Card`, `Spacer`, `Divider`, `Badge`, `mapAction`),
  `lib/UI/{text,retained,app}.joyeer` simplified with string interpolation and
  rvalue `consume` elision; `UI.NativeOracle`, `UI.TestsDebug`,
  `UI.TestsOptimized`, and `UI.Fern` pass (4/4); `example/ui-m3-todo/` and
  `example/ui-m3-settings/` built in Release via `fern build` and smoke-tested on
  Windows ARM64 (`HWND` created, `0.00 ms` idle CPU, ~87 MB WS / ~101 MB Private,
  clean `WM_CLOSE` exit `0` with zero runtime leaks).

### Phase 4 (M4): Desktop production capabilities and cross-platform delivery

- [ ] **Toolchain — Windows GUI subsystem option.** Write a decision record and
  add opt-in `/SUBSYSTEM:WINDOWS` support in
  [compiler/codegen/linker.cpp](../../compiler/codegen/linker.cpp) and `fern`'s
  `project.toml` so release GUI apps launch without a console window.
- [ ] **Toolchain — macOS `-framework` link support.** Write a decision record
  and add framework linking in
  [compiler/codegen/linker.cpp](../../compiler/codegen/linker.cpp) and `fern`
  (`[native.macos] frameworks = [...]`) for `Cocoa`, `Metal`, `QuartzCore`, and
  `CoreText`.
- [ ] **UI controls — `TextField`, IME, and clipboard.** Add Win32
  `WM_IME_COMPOSITION` / candidate-window positioning, caret/selection/undo in
  the retained arena, and system clipboard integration.
- [ ] **macOS backend.** Implement `AppKit` window/CAMetalLayer + `CoreText`
  text shim alongside `sokol_gfx` (`SOKOL_METAL`) behind the same
  `PlatformHAL` C ABI, reusing 100% of the pure-Joyeer atlas, Flexbox,
  retained arena, and component layers.
- [ ] **Linux backend.** Implement `Wayland`/`X11` window + `HarfBuzz`/`FreeType`
  text shim alongside `sokol_gfx` (`SOKOL_GLCORE` / `SOKOL_VULKAN`) behind
  `PlatformHAL`.
- [ ] **Desktop polish.** Custom frameless titlebars, keyboard shortcuts, drag
  and drop, and baseline accessibility hooks.

## Open questions

None currently open. Settled choices:
- **GPU renderer**: `sokol_gfx` first (paired with a thin native window/event
  loop, no `sokol_app`), with the 4 core shaders (`Quad`, `Shadow`,
  `MonochromeSprite`, `PolychromeSprite`) maintained directly as small native
  backend shader strings (HLSL/MSL/GLSL) with zero build-time `sokol-shdc`
  dependency.
- **Repository placement**: optional CMake-staged module under `lib/UI/`
  (including `lib/UI/PlatformHAL/`), following `lib/Compression/`.
- **Parameterized event handlers**: use value-capturing escaping closures
  (Plan 0014 Phase 3) as the single mechanism ("one way to do each thing"); do
  not add enum-case constructors as bare function values.
- **Explicit parameter labels**: preserve Joyeer's mandatory call-site labels
  ([§3.2.1](../../specs/03-declarations.md#321-parameters-labels)) everywhere
  with no UI exception.

## Out of scope

- ARC, garbage collection, reference types, or Swift-style `@State`/`@Binding`
  property wrappers.
- Wrapping native OS widgets (`HWND` buttons, `NSButton`, GTK widgets).
- Using `sokol_app` for the desktop window/event loop (desktop apps need
  on-demand 0%-CPU idle waiting, explicit wake-up, multi-window handles, and
  native IME hooks; only `sokol_gfx` is used for GPU rendering).
- Separate enum-case-constructor-as-function-value shorthand (closures cover
  both non-capturing and context-capturing handlers uniformly).
- General Swift `@resultBuilder` macro/overload machinery or arbitrary
  compile-time DSLs.
- Full CSS layout specification (CSS Grid, floats, complex multi-line
  `flex-wrap` in V1).
- Mobile (iOS/Android) and Web/WASM targets in this plan.
- Subpixel ClearType dual-source blending in M1 (start with `R8_UNORM`
  grayscale atlas at physical DPI; revisit only if low-DPI text quality
  requires it).

## Progress log

- 2026-12-04: Completed Phase 3 (M3) declarative UI ergonomics, core language
  prerequisites, and M3 demos on Windows ARM64 (with Plan 0014 Phase 3's
  closures and generic methods remaining tracked in Plan 0014):
  - Implemented and reviewed [decision 0042](../decisions/0042-trailing-collection-blocks.md)
    Part B (`@collect` trailing collection blocks across parser, name resolution,
    type checking, semantic analysis, IR lowering, and runtime `arrayDrainAppend` /
    `arrayCopyAppend`), [decision 0046](../decisions/0046-string-interpolation.md)
    (`"\(expr)"` string interpolation across lexer, parser, frontend, IR lowering,
    and runtime formatters), and [decision 0047](../decisions/0047-rvalue-consume-elision.md)
    (rvalue `consume` elision for consuming arguments and receivers).
  - Upgraded `lib/UI/element.joyeer` (`@collect` on `View`, `VStack`, `HStack`,
    `ScrollView`, plus `Card`, `Spacer`, `Divider`, `Badge`, `mapAction`) and
    simplified `lib/UI/{text,retained,app}.joyeer` with string interpolation and
    rvalue `consume` elision.
  - Built and verified `example/ui-m3-todo/` and `example/ui-m3-settings/` on
    Windows ARM64 (`0.00 ms` idle CPU, ~87 MB WS / ~101 MB Private, clean exit `0`,
    zero leaks), alongside `UI.*` (4/4), `E2ECollectBlocksO0..O3`,
    `E2EStringInterpolationO0..O3`, `RuntimeCoreObjectSymbols`, and all compiler
    unit test suites.
- 2026-12-04: Completed Phase 2 (M2) declarative UI core, Retained Arena, TEA
  runtime, and interactive demos on Windows ARM64 (with Plan 0014 Phase 2's
  `Hashable` + hashed `Dict` + views remaining tracked in Plan 0014):
  - Added `lib/UI/style.joyeer` (`Style` with `.Group`/`.Hover`/`.Transition`,
    `ResolvedStyle`, smooth interpolation) and `lib/UI/element.joyeer`
    (`Element<A>`, `View`, `VStack`, `HStack`, `Text`, `Button`, `Checkbox`,
    `ScrollView`).
  - Added `lib/UI/retained.joyeer` (Xilem-style `RetainedTree` arena with
    structural + explicit `key:` reconciliation preserving scroll offsets,
    focus, and hover transitions; `Equatable`-backed `MemoCache`; reverse-paint-order
    clipped `hitTest`; 120fps transition stepping; DirectWrite-measured layout
    and `Scene` painting).
  - Added thread-safe completed-task queue (`joyeer_ui_window_complete_task` /
    `poll_completed_task` / `joyeer_ui_monotonic_ns`) in `UI.PlatformHAL` and
    TEA runtime `lib/UI/app.joyeer` (`Command<A>`, `TaskReply<A>`, linear
    `AppTasks<A>` bridging `spawn` + SPSC `Channel` + `WakeHandle`, `runApp`).
  - Fixed a compiler lowering check in `compiler/ir/lowering/module.cpp` so
    parameterized types interned by `noncopyableSpans` do not trigger false
    `ir-lowering.missing-type` errors on generic structs containing generic
    arrays (`AppTasks<A>`).
  - Coalesced glyph atlas uploads through a CPU shadow buffer and dirty rect
    in `lib/UI/PlatformHAL/native/ui_sokol.c` (at most one D3D11
    `UpdateSubresource` per frame instead of per glyph), cutting ARM64 D3D11
    private memory from ~262 MB to ~37 MB on `ui-m2-counter` and ~355 MB to
    ~102 MB on `ui-m2-file-viewer`.
  - Verified `UI.NativeOracle`, `UI.TestsDebug`, `UI.TestsOptimized`, `UI.Fern`,
    `example/ui-m2-counter/` (`0.00 ms` idle CPU, exit `0`), and
    `example/ui-m2-file-viewer/` (async `System.readFileUtf8` via `spawn`,
    `0.00 ms` idle CPU, exit `0`).
- 2026-12-04: Completed Phase 1 (M1) on Windows ARM64:
  - Language prerequisites accepted and implemented with `language-designer`,
    `type-system-reviewer`, and `ir-backend-reviewer` reviews:
    [decision 0044](../decisions/0044-expected-return-type-generic-inference.md)
    (expected-return-type generic inference, §20.4.1),
    [decision 0045](../decisions/0045-function-parameter-default-values.md)
    (function parameter default values, §3.2.5), and `??` nil-coalescing
    (§5.12 & §8.5, also checked off in Plan 0014 Phase 3).
  - Native DirectWrite text bridge (`lib/UI/PlatformHAL/native/ui_dwrite.cpp` +
    `text.joyeer`), D3D11 sub-rect atlas upload + `MonochromeSprite` /
    `PolychromeSprite` HLSL pipelines (`ui_sokol.c`), pure-Joyeer 2D Shelf
    `GlyphAtlas` + `TextSystem` line-shaping cache (`lib/UI/{atlas,text}.joyeer`),
    and pure-Joyeer SoA Flexbox engine (`lib/UI/layout.joyeer`).
  - Verified `UI.NativeOracle`, `UI.TestsDebug`, `UI.TestsOptimized`, `UI.Fern`,
    `E2EExpectedReturnInferenceO0..O3`, `E2EDefaultParametersO0..O3`,
    `E2ENilCoalescingO0..O3`, `E2EOptimizedDebugInfoIsVerified`, and
    `example/ui-m1-demo/` (`0.00 ms` idle CPU delta, clean exit `0`).
- 2026-12-04: Completed Phase 0 (M0) GPU window and core primitives on Windows
  ARM64: accepted [decision 0043](../decisions/0043-ui-platform-hal-and-scene-abi.md);
  added optional `JOYEER_BUILD_UI` CMake/Fern staging (`UI.PlatformHAL` + pure-Joyeer
  `UI`, pinned `floooh/sokol` commit `53d67d8a17025a75110f77acc805bfbba05e8e80`
  with license staging); implemented Win32 Per-Monitor V2 DPI window,
  generational slot-table handles, coalesced 32B event ring buffer, 0%-CPU
  `MsgWaitForMultipleObjectsEx` loop, `sokol_gfx` (`SOKOL_D3D11`) instanced
  `Quad` + analytical `Shadow` renderer, `tests/lib/UI/` (`UI.NativeOracle`,
  `UI.TestsDebug`, `UI.TestsOptimized`, `UI.Fern`), and `example/ui-m0-demo/`
  (verified `0.00 ms` idle CPU delta and clean exit status `0`).
- 2026-12-03: Completed Phase 0 language prerequisite (`Int <-> Float/Double`
  and `Float <-> Double` conversions): `language-designer` approved decision
  0041 and spec amendments; implemented across type checking, constant
  evaluation, IR lowering, IR verifier, and LLVM backend; reviewed by
  `type-system-reviewer` and `ir-backend-reviewer`; verified unit and E2E
  suites (`-O0`..`-O3`) on Windows ARM64 Debug.
- 2026-12-03: Settled all remaining open questions (hand-written native shaders
  for `sokol_gfx`, value-capturing escaping closures as the single parameterized
  event mechanism, mandatory parameter labels preserved) and moved status to
  `in progress` to start Phase 0 (M0).
- 2026-12-03: Settled two open questions per user direction: use `sokol_gfx`
  first for the GPU renderer (paired with a thin native desktop window/event
  loop) and place `UI`/`PlatformHAL` under `lib/UI/` as an optional
  CMake-staged module following `lib/Compression/`. Updated `docs/impl/ui.md`
  to match.
- 2026-12-03: Drafted initial specifications and proposals for plan 0017:
  [impl/ui.md](../impl/ui.md) (Platform HAL C ABI, GPU primitive binary
  layouts, Glyph Atlas, Flexbox, and TEA/style contracts),
  [decision 0041](../decisions/0041-numeric-float-integer-conversions.md)
  (proposed `Int <-> Float/Double` conversions), and
  [decision 0042](../decisions/0042-trailing-collection-blocks.md) (proposed
  expected-return-type generic inference and `@collect` trailing blocks). All
  items remain open pending `language-designer` review and implementation.
- 2026-12-03: Created plan 0017 capturing the full GPU-rendered desktop UI
  framework roadmap (M0–M4), locked architectural choices (TEA + pure-function
  components, React-style `styles: [Style]`, pure-Joyeer Flexbox, native text
  shaping to GPU Glyph Atlas), and aligned language/toolchain prerequisites with
  plan 0014.
