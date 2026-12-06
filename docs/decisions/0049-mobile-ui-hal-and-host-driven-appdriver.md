# 0049: Mobile UI PlatformHAL Extensions and `AppDriver` Architecture

- Status: accepted (2026-12-06)
- Spec: library contract in [docs/impl/ui.md](../impl/ui.md); extends
  [decision 0043](0043-ui-platform-hal-and-scene-abi.md) and builds on
  [§19 C Interoperation](../../specs/19-c-interop.md)

## Context

[Plan 0018](../plan/0018-ios-ipados-ui-apps.md) brings Joyeer's pure-Joyeer
`lib/UI/` stack to iPhone and iPad. Extending [decision 0043](0043-ui-platform-hal-and-scene-abi.md)
from desktop (Win32 / AppKit) to iOS/iPadOS (UIKit) introduces two hard
constraints:

1. **UIKit main-thread `CFRunLoop` ownership vs. Joyeer's no-C-callback invariant (§19.6):**
   On iOS, `UIApplicationMain` owns the main thread's `CFRunLoop`; blocking it
   with a desktop `while` loop triggers watchdog termination. Conversely,
   Joyeer does not support general C-to-Joyeer callbacks (§19.6), has no
   mutable global variables, and `AppTasks<A>` holds linear `JoinHandle<Void>`
   values that cannot be moved through raw layout intrinsics outside the
   runtime prelude.
2. **Mobile-specific surface geometry, input, and lifecycle:**
   iPhone and iPad apps require Safe Area insets (Dynamic Island, Home
   indicator, iPad multitasking chrome), touch events with tap-vs-scroll
   disambiguation and kinetic deceleration, and strict background GPU
   suspension (iOS terminates processes that submit Metal command buffers while
   backgrounded).

## Options considered

1. **Drive `AppDriver.step()` on the UIKit main thread via a C callback (`@c_export` or `callback_address`).**
   - Rejected: breaks Decision 0043 invariant #1 ("No C callbacks into Joyeer"),
     cannot box linear `AppTasks<A>` without special-casing compiler prelude
     rules, and forces user applications or `UI` to manage raw heap-allocated
     state across C callbacks.
2. **Keep UIKit exclusively on the iOS main thread and run Joyeer's `joyeer_entry_run` + `AppDriver<S, A>` on a dedicated Joyeer thread synchronized with UIKit via the poll-based ring buffer, a condition variable, and a render mutex.**
   - Chosen: preserves Decision 0043's zero-callback contract, keeps UIKit's
     `CFRunLoop` 100% responsive, lets `AppDriver<S, A>` and linear
     `AppTasks<A>` live cleanly on the Joyeer thread's stack inside `runApp`
     (so user apps write identical `func main() { let _ = runApp(...) }` across
     Windows, macOS, iPhone, and iPad), and synchronizes `DidEnterBackground`
     cleanly by acquiring the render mutex before returning to UIKit so zero
     Metal submissions occur in the background.

## Decision

1. **Backward-compatible `PlatformHAL` C ABI additions (`joyeer_ui_*`).**
   - Add `int32_t joyeer_ui_window_safe_area(int64_t window, uint8_t* out_insets_16b)`
     writing four little-endian `Float` values (`top`, `right`, `bottom`,
     `left`) in logical pixels. Desktop backends (Win32, AppKit) return
     `(0, 0, 0, 0)`; UIKit returns `view.safeAreaInsets`.
   - Extend the existing 32-byte little-endian event wire format with mobile
     event kinds (keeping all desktop event kinds `1..12` unchanged):
     - `13` = `TouchBegan` (`x`, `y` logical; `a` = `touch_id`)
     - `14` = `TouchMoved` (`x`, `y` logical; `a` = `touch_id`)
     - `15` = `TouchEnded` (`x`, `y` logical; `a` = `touch_id`)
     - `16` = `TouchCancelled` (`x`, `y` logical; `a` = `touch_id`)
     - `17` = `AppLifecycle` (`a`: `0`=Active, `1`=Inactive, `2`=Background, `3`=MemoryWarning)
     - `18` = `KeyboardInsetsChanged` (`x` = logical bottom inset, `y` = animation duration ms)
     - `19` = `SafeAreaChanged` (signals caller to re-query `joyeer_ui_window_safe_area` and relayout)
   - Keep `joyeer_ui_window_wait_events(window, timeout_ms)` as the single
     blocking wait primitive: on desktop it waits on Win32/AppKit events; on
     iOS it sleeps on a `pthread_cond_t` (woken immediately by UIKit touches,
     resize/safe-area changes, `CADisplayLink` VSync when animating, lifecycle
     transitions, or `joyeer_ui_window_wake_up` from background `spawn` tasks).

2. **`AppDriver<S, A>` split in `lib/UI/app.joyeer`.**
   - Factor `runApp` into a steppable `AppDriver<S, A>` holding the retained
     tree, `Scene`, `Window`, `TextSystem`, `AppTasks<A>`, TEA state, and
     touch/kinetic-scroll state, with `step(nowNs:)`, `needsAnimationFrame()`,
     `isRunning()`, and `consuming func shutdown()`.
   - `runApp` remains the single public entry point for desktop and iOS apps:
     it creates an `AppDriver`, drives `step` + `window.waitEvents(timeoutMs:)`
     (using `-1` when idle for ~0% CPU and `8` ms / VSync while transitions or
     kinetic scroll are active), and calls `consume driver.shutdown()` on exit.
   - `AppDriver` passes current logical `SafeArea` insets (`Edges`) to the
     root layout container (or exposes `safeArea` via `AppOptions.respectSafeArea`,
     default `true`, applying safe-area padding at the viewport boundary so
     existing desktop apps work unchanged on notched iPhones and iPads).

3. **Touch interaction and kinetic scrolling in `lib/UI/retained.joyeer`.**
   - Track the primary active touch (`touchId`, start position, last position,
     scroll-drag flag, velocity, and timestamp).
   - Touch movement exceeding a 6 pt slop threshold transitions a press inside
     a `ScrollView` into a scroll drag, suppressing the button tap action on
     release and updating `scrollOffsetY` directly with the finger.
   - On `TouchEnded`, release velocity feeds exponential kinetic deceleration
     (`dtMs`-normalized for 60 Hz and 120 Hz ProMotion) until velocity falls
     below threshold or hits scroll bounds.
   - Touch events never leave a sticky hover highlight on touch screens.

4. **iOS host thread and background Metal synchronization (`ui_uikit.m`).**
   - The Xcode host shell runs `UIApplicationMain` on thread 0.
     `didFinishLaunchingWithOptions:` creates the `UIWindow` and `CAMetalLayer`-backed
     `UIView`, stores the active window slot, and launches `joyeer_entry_run`
     on a dedicated Joyeer thread (8 MiB stack).
   - `joyeer_ui_window_create` on iOS attaches to the host `UIWindow`/`CAMetalLayer`
     (ignoring desktop-only title/size flags and reading actual logical/physical
     dimensions, `displayScale`, and `safeAreaInsets`).
   - `ui_uikit.m` guards Metal frame submission with a per-window render mutex:
     on `UIApplicationDidEnterBackgroundNotification`, the main thread acquires
     the render mutex, sets `win->backgrounded = true`, pauses `CADisplayLink`,
     and releases the mutex before returning to UIKit — guaranteeing zero GPU
     work in the background.

## Consequences

- **Easier:**
  - Desktop and iOS/iPadOS applications share 100% identical Joyeer code
    (`func main() { let _ = runApp(...) }`).
  - Zero C-to-Joyeer callbacks, zero global mutable state, and deterministic
    cleanup of linear `AppTasks<A>` and `Window`/`TextSystem` resources.
  - `AppDriver` step logic, touch tap-vs-drag disambiguation, kinetic
    scrolling, and safe-area layout are unit-testable headlessly via `fern test`.
- **Harder / trade-offs:**
  - Multi-window iPad scenes (`UIScene` with multiple simultaneous windows) are
    deferred to a later phase; Phase 4 binds one primary `UIWindow` per app
    process.
  - Native UIKit text input (`UIKeyInput` / soft keyboard) in Phase 5 will
    marshal focus requests back to the UIKit main thread via
    `dispatch_async(dispatch_get_main_queue(), ...)`.

## Evidence

- Verified `lib/UI/` Phase 2 Apple HAL (`ui_sokol_metal.m`, `ui_coretext.m`,
  `ui_macos.m`) passing `UI.NativeOracle`, `UI.TestsDebug`, `UI.TestsOptimized`,
  and `UI.Fern` (4/4) on macOS ARM64 with zero leaks.
