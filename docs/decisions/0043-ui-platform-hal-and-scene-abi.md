# 0043: Desktop UI Platform HAL and Scene ABI

- Status: accepted (2026-12-04, Phase 0 / M0 baseline)
- Spec: library contract in [docs/impl/ui.md](../impl/ui.md); builds on
  [§19 C Interoperation](../../specs/19-c-interop.md),
  [decision 0015](0015-noncopyable-and-linear-types.md), and
  [decision 0038](0038-scoped-native-memory.md)

## Context

[Plan 0017](../plan/0017-desktop-ui-framework.md) introduces a GPU-rendered
desktop UI framework under `lib/UI/`. Its native boundary must satisfy four
hard constraints:

1. **Restricted C interop ([§19](../../specs/19-c-interop.md))**: Joyeer does
   not support C-to-Joyeer callbacks, arbitrary C structs across FFI, or raw
   pointers in public Joyeer APIs.
2. **Deterministic resource cleanup and concurrency safety**: native windows
   and GPU swapchains must close deterministically via `deinit`, while
   background Joyeer `spawn` tasks must be able to wake the UI thread safely
   even if the window is closing or already destroyed.
3. **Zero-cost, dependency-isolated packaging**: non-UI programs and
   `JoyeerRuntime` must never link windowing or graphics libraries.
4. **Cross-platform portability without build-time shader tooling**: M0 targets
   Windows (`Win32` + `DXGI`/`D3D11`), with macOS (`AppKit`/`Metal`) and Linux
   (`Wayland`/`X11` + `GL`/`Vulkan`) following in M4 behind the same Joyeer
   contract.

## Options considered

1. **Use `sokol_app` + `sokol_gfx` with callbacks into Joyeer.**
   - Rejected: `sokol_app` owns the main loop via C callbacks (incompatible with
     §19.6), redraws continuously instead of sleeping at 0% CPU until OS events
     or `wake_up` arrive, and does not expose multi-window handles or native
     IME hooks.
2. **Raw pointers cast to `Int` for window handles.**
   - Rejected: if a background `spawn` task calls `joyeer_ui_window_wake_up`
     after the main thread runs `Window.deinit()`, dereferencing a raw pointer
     causes use-after-free.
3. **Expose `sokol_gfx` or D3D11/Metal directly in `UI` with `native-bindings = true` on `UI`.**
   - Rejected: grants every pure-Joyeer layout, atlas, and widget file
     authorization to declare `@c_extern` and memory intrinsics, violating
     least-privilege module isolation (§19.1).
4. **Use `sokol_gfx` behind a thin native C shim, two-module split (`UI.PlatformHAL` + `UI`), generational slot-table handles, poll-based ring buffer, and flat `[UInt8]` instanced primitive buffers.**
   - Chosen: isolates all `@c_extern` and intrinsics in `UI.PlatformHAL`,
     prevents UAF on concurrent wake-ups, keeps 0%-CPU idle waiting, needs no
     `sokol-shdc` build tool, and lets the GPU backend be swapped later without
     touching Joyeer code.

## Decision

1. **Two-module authorization split under `lib/UI/`, gated by `JOYEER_BUILD_UI`.**
   - `JOYEER_BUILD_UI` defaults to `OFF` in M0 (Windows-only native backend;
     configuring `JOYEER_BUILD_UI=ON` on non-Windows fails fast until M4 adds
     macOS/Linux backends).
   - `UI.PlatformHAL` is staged with `native-bindings = true` and
     `native-libraries = ['native/JoyeerUI.lib']`, linking a static `/MT` C11
     archive built by CMake with pinned `floooh/sokol` (`FetchContent`, exact
     commit hash, MIT/zlib license staged under `licenses/sokol-LICENSE`).
   - `UI` declares `dependencies = ['UI.PlatformHAL']` and **no**
     `native-bindings`, exposing pure-Joyeer `Color`, `Rect`, `Corners`,
     `Edges`, `Quad`, `Shadow`, `Scene`, `Window`, `WakeHandle`,
     `WindowMetrics`, and `WindowEvent`.
   - On Windows, `JoyeerUI` embeds `#pragma comment(lib, ...)` directives for
     `user32.lib`, `gdi32.lib`, `d3d11.lib`, and `dxgi.lib` so `lld-link`
     resolves them from the Windows SDK `/LIBPATH:` only for executables that
     import `UI`, with zero linker changes and zero cost to non-UI programs.

2. **Generational slot-table window handles (`int64_t`).**
   - Native windows live in a fixed 64-slot table guarded by an `SRWLOCK`.
   - Valid handles encode `((int64_t)generation << 16) | (slot_index + 1)`
     (`0` is always invalid).
   - `joyeer_ui_window_destroy` is idempotent on `0` and stale handles.
   - `joyeer_ui_window_wake_up` validates the generation under lock, sets an
     atomic pending flag to coalesce redundant wake-ups, and posts `WM_APP + 1`
     (`PostMessageW`). Calling it on a destroyed handle returns
     `JOYEER_UI_ERR_INVALID_HANDLE` (`-2`) without touching freed memory.
   - Joyeer wraps the handle in a noncopyable `deinit` struct (`NativeWindow` /
     `Window`) with an explicit `consuming func close()`, and exposes a small
     copyable `WakeHandle` that may move into `spawn` tasks.

3. **Poll-based event loop and 32-byte wire layout.**
   - `WndProc` never calls into Joyeer. It writes 32-byte little-endian event
     records into a per-window 1024-entry ring buffer with monotonic
     nanosecond timestamps (`QueryPerformanceCounter`).
   - Consecutive `MouseMove` or `Resized` events coalesce in place when the
     tail event has the same kind so fast pointer movement or live window
     resizing never overflows the queue. If the buffer fills, the oldest
     coalescable motion event or oldest record is evicted deterministically and
     `CloseRequested` is never dropped.
   - `joyeer_ui_window_wait_events(window, timeout_ms)` pumps queued OS
     messages (`PeekMessageW`) and sleeps via `MsgWaitForMultipleObjectsEx`
     when idle (`timeout_ms < 0` blocks indefinitely; `0` is non-blocking;
     `> 0` waits up to `timeout_ms`). `WM_PAINT` validates the dirty region so
     an idle window consumes ~0% CPU.
   - `joyeer_ui_window_metrics(window, out_metrics_20b)` writes 20 bytes LE:
     `u32 logical_width`, `u32 logical_height`, `u32 physical_width`,
     `u32 physical_height`, `f32 dpi_scale`.

4. **Window creation flags and headless/WARP testability.**
   - `JOYEER_UI_WINDOW_RESIZABLE` (`1 << 0`): allow interactive resizing.
   - `JOYEER_UI_WINDOW_HIDDEN` (`1 << 1`): create the window without showing
     it on screen (used for automated tests).
   - `JOYEER_UI_WINDOW_SOFTWARE_ADAPTER` (`1 << 2`): request D3D11 WARP
     software rendering directly; normal creation tries `D3D_DRIVER_TYPE_HARDWARE`
     first and automatically falls back to `D3D_DRIVER_TYPE_WARP` if no
     hardware adapter is available.

5. **Instanced GPU primitive wire layouts and `sokol_gfx` contract.**
   - Primitive arrays are packed little-endian into `[UInt8]` by
     `UI.PlatformHAL` using `joyeer_intrinsic_float_bits` (`Float -> UInt32`,
     zero C calls per field). `Float` decoding from metrics/events uses
     `float joyeer_ui_bits_to_f32(uint32_t bits)`.
   - All primitive records are multiples of 16 bytes, use physical pixel
     coordinates, embed their own `ContentMask` clip rectangle, and store
     premultiplied linear RGBA `Float[4]` colors:
     - `Quad` — **96 bytes**: `bounds` (0), `clip` (16), `background` (32),
       `border_color` (48), `corner_radii` (64), `border_widths` (80).
     - `Shadow` — **64 bytes**: `bounds` (0), `clip` (16), `color` (32),
       `corner_radius, blur_radius` (48), `offset_x, offset_y` (56).
     - `MonochromeSprite` — **64 bytes** (M1): `bounds` (0), `clip` (16),
       `uv_bounds` (32), `color` (48).
     - `PolychromeSprite` — **64 bytes** (M1+): `bounds` (0), `clip` (16),
       `uv_bounds` (32), `tint` (48).
   - `sokol_gfx` (`SOKOL_D3D11` on Windows) receives primitives via dynamic
     `SG_USAGE_STREAM` per-instance vertex buffers (`SG_VERTEXSTEP_PER_INSTANCE`),
     matching `Quad` (6x `float4`) and `Shadow` (4x `float4`) directly without
     requiring OpenGL 4.3 SSBOs on future Linux targets.
   - Shaders are maintained as small hand-written native HLSL `vs_4_0`/`ps_4_0`
     strings compiled by `sokol_gfx`'s D3D11 backend (no `sokol-shdc` build
     tool). M0 draws `Shadows` then `Quads` with premultiplied alpha blending;
     M1 adds `MonochromeSprite` and interleaved batch ordering as needed.

6. **Status codes.**
   - `0` (`JOYEER_UI_OK`): success.
   - `-1` (`JOYEER_UI_ERR_INVALID_ARGUMENT`): null/misaligned buffer, negative
     count, or non-positive initial dimensions.
   - `-2` (`JOYEER_UI_ERR_INVALID_HANDLE`): `0`, closed, or stale generation.
   - `-3` (`JOYEER_UI_ERR_PLATFORM`): Win32/DXGI/D3D11/sokol failure.
   - `-4` (`JOYEER_UI_ERR_UNSUPPORTED`): feature not yet implemented in this
     milestone (e.g. M1 atlas calls in M0) or unsupported platform.

## Consequences

- **Easier**: M0 requires zero compiler or linker changes; pure-Joyeer `UI`
  stays free of `native-bindings`; automated CTests can run full D3D11 +
  `sokol_gfx` frame submissions headless via `HIDDEN | SOFTWARE_ADAPTER`
  without popping up windows; M4 backends (AppKit/Metal, Wayland/GL) plug into
  the identical C ABI and wire formats.
- **Harder**: `UI.PlatformHAL` and the C shim must maintain exact byte-offset
  parity for wire records, enforced by shared C + Joyeer roundtrip tests in
  `tests/lib/UI/`.
- **Testing**: `UIOracle` (C) tests handle-table generation safety, ring-buffer
  coalescing, and hidden WARP `Quad`/`Shadow` submission; `UITests` (Joyeer /
  `fern test`) tests wire byte layouts, noncopyable `Window` `deinit`,
  cross-thread `spawn` + `WakeHandle.wakeUp()`, and `Scene.submit`.

## Evidence

- Matches the existing optional native-module pattern validated by
  [Compression](../impl/compression.md) (`FetchContent` pinned C dependency,
  static `/MT` archive, staged `licenses/`, `JOYEER_BUILD_*` CMake gate).
- Obeys [§19.4.4](../../specs/19-c-interop.md#1944-bare-byte-pointers)
  (`pointer:` `[UInt8]` buffers) and
  [§19.6](../../specs/19-c-interop.md#196-ownership-errors-and-control-flow)
  (no native callbacks into Joyeer).
