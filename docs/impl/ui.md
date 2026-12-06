# Desktop UI Framework Specification

> **Status:** in progress — Phase 0 (M0) Platform HAL & Scene ABI accepted in
> [decision 0043](../decisions/0043-ui-platform-hal-and-scene-abi.md); M1–M4
> layers remain proposed design contracts. Tracks
> [plan 0017](../plan/0017-desktop-ui-framework.md). Language extensions
> referenced by later milestones (such as `Int <-> Float/Double` casts and
> `@collect` trailing blocks) are governed by their own decision records and
> [the language specification](../../specs/README.md).

## 1. Architecture and module boundaries

The framework lives under `lib/UI/` as an optional CMake-built, staged standard
module (following the same opt-in packaging pattern as
[Compression](compression.md), gated by `JOYEER_BUILD_UI` so core
`JoyeerRuntime` and non-UI executables acquire zero graphics or windowing
dependencies). It is split into four layers so that all stateful UI logic,
layout, glyph packing, and scene construction are written once in pure Joyeer
while native OS and GPU bindings stay behind a narrow, poll-based C ABI.

```text
+-------------------------------------------------------------------+
| lib/UI/ — UI (pure Joyeer, public)                                |
|   Element<A>, Style, View/VStack/HStack/Text/Button/ScrollView,   |
|   Retained Arena, Reconcile, Memo, HitTest, TEA runApp, Command   |
+-------------------------------------------------------------------+
| lib/UI/ — UI.Layout (pure Joyeer) | UI.Text (pure Joyeer)         |
|   SoA Flexbox LayoutTree          |   GPU Glyph Atlas (Shelf)     |
|   Measure callbacks & DPI         |   Line shaping & glyph caches |
+-------------------------------------------------------------------+
| lib/UI/PlatformHAL/ (Joyeer wrapper with native-bindings = true)  |
|   Noncopyable Window/Renderer/TextEngine (deinit)                 |
|   Packs/unpacks flat [UInt8] buffers across @c_extern             |
+-------------------------------------------------------------------+
| lib/UI/PlatformHAL/native/ (C11/C++/Obj-C++, compiled by CMake)   |
|   GPU:    sokol_gfx (pinned via FetchContent: D3D11 / Metal / GL) |
|   Window: Win32 (M0) / AppKit (M4) / Wayland+X11 (M4)             |
|   Text:   DirectWrite (M1) / CoreText (M4) / HarfBuzz+FT (M4)     |
+-------------------------------------------------------------------+
```

> **Why `sokol_gfx` without `sokol_app`?** `sokol_gfx` provides a clean,
> single-header cross-platform GPU abstraction (D3D11 on Windows, Metal on
> macOS, OpenGL/Vulkan on Linux) with minimal build footprint and MIT/zlib
> licensing. Window creation and event pumping stay in our own thin native
> layer so desktop apps get true on-demand 0%-CPU idle waiting, thread-safe
> `windowWakeUp`, multi-window handles, Per-Monitor DPI, and native IME hooks.
> Because `sokol_gfx` sits strictly behind `lib/UI/PlatformHAL/native/`, the
> GPU backend can later be swapped to direct D3D11/Metal/Vulkan without
> changing a single line of Joyeer code.

### Design invariants

1. **No C callbacks into Joyeer.** OS messages are pushed into a native ring
   buffer inside the C shim and pulled by Joyeer on the main thread via
   `poll_event`. This obeys Joyeer's restricted C interop contract
   ([§19.6](../../specs/19-c-interop.md#196-ownership-errors-and-control-flow)).
2. **No raw pointers in public Joyeer APIs.** Native handles stay opaque `Int`
   tokens inside `UI.PlatformHAL` and are wrapped in noncopyable `deinit`
   structs (`Window`, `TextEngine`).
3. **Flat byte wire format.** All bulk data crossing C <-> Joyeer (events,
   instanced GPU primitives, shaped glyph runs, rasterized glyph bitmaps) uses
   explicit little-endian fixed-offset byte layouts in `[UInt8]` passed via
   `pointer:` ([§19.4.4](../../specs/19-c-interop.md#1944-bare-byte-pointers)).
4. **Logical vs. physical coordinates.** Public UI styles and Flexbox operate in
   device-independent logical pixels (`Float`). Native window surfaces, swapchain
   buffers, and rasterized glyph bitmaps use physical pixels
   (`logical * dpi_scale`), with final layout rectangles rounded to physical
   pixel boundaries.

---

## 2. Platform HAL C ABI (`joyeer_ui_*`)

All functions use the target's ordinary C calling convention and fixed-width
scalar types ([§19.4](../../specs/19-c-interop.md#194-c-scalar-representations)).
Status results use `Int32` (`0` = success, negative = platform error code).
Opaque handles are `Int` (`0` = invalid/failed).

### 2.1 Window and event loop

Window handles use a 64-slot generational table (`((generation << 16) | (slot + 1))`,
`0` = invalid) guarded by an OS lock so `joyeer_ui_window_wake_up` is
thread-safe even if called concurrently with `joyeer_ui_window_destroy`
([decision 0043](../decisions/0043-ui-platform-hal-and-scene-abi.md)).

Status codes: `0` = OK, `-1` = invalid argument, `-2` = invalid/closed handle,
`-3` = platform/GPU failure, `-4` = unsupported.
Window creation `flags`: `1` = `RESIZABLE`, `2` = `HIDDEN`,
`4` = `SOFTWARE_ADAPTER` (request WARP directly; default tries hardware first
and falls back to WARP).

```c
// Create a Per-Monitor DPI-aware window + attached GPU swapchain/renderer.
// Returns an opaque non-zero handle on success, or 0 on failure.
int64_t joyeer_ui_window_create(
    const uint8_t* title_utf8, int64_t title_len,
    int32_t logical_width, int32_t logical_height,
    uint32_t flags);

// Destroy window, GPU resources, and release all native memory. Idempotent on 0.
void joyeer_ui_window_destroy(int64_t window);

// Query current window metrics into a 20-byte buffer:
//   [0..4)  u32 logical_width
//   [4..8)  u32 logical_height
//   [8..12) u32 physical_width
//   [12..16) u32 physical_height
//   [16..20) f32 dpi_scale
int32_t joyeer_ui_window_metrics(int64_t window, uint8_t* out_metrics_20b);

// Query current window safe-area insets into a 16-byte buffer (Decision 0049):
//   [0..4)  f32 top    [4..8)  f32 right
//   [8..12) f32 bottom [12..16) f32 left (all in logical pixels; 0 on desktop)
int32_t joyeer_ui_window_safe_area(int64_t window, uint8_t* out_insets_16b);

// Block until at least one OS event or wake-up arrives, or timeout_ms elapses.
// timeout_ms < 0 waits indefinitely; timeout_ms == 0 pumps without blocking.
// Returns 1 if events are queued, 0 on timeout, < 0 on fatal error.
int32_t joyeer_ui_window_wait_events(int64_t window, int32_t timeout_ms);

// Pop one 32-byte event record from the native ring buffer.
// Returns 1 if an event was written, 0 if the queue is empty.
int32_t joyeer_ui_window_poll_event(int64_t window, uint8_t* out_event_32b);

// Thread-safe wake-up callable from background Joyeer tasks (e.g., PostMessageW).
int32_t joyeer_ui_window_wake_up(int64_t window);

// Reinterpret IEEE 754 binary32 bits as Float for little-endian wire decoding.
float joyeer_ui_bits_to_f32(uint32_t bits);
```

#### Event wire layout (32 bytes, little-endian)

| Offset | Type | Field | Notes |
|---|---|---|---|
| `0` | `UInt32` | `kind` | `1`=CloseRequested, `2`=Resized, `3`=DpiChanged, `4`=MouseMove, `5`=MouseDown, `6`=MouseUp, `7`=MouseWheel, `8`=KeyDown, `9`=KeyUp, `10`=TextInput, `11`=WakeUp, `12`=FocusChanged, `13`=TouchBegan, `14`=TouchMoved, `15`=TouchEnded, `16`=TouchCancelled, `17`=AppLifecycle, `18`=KeyboardInsetsChanged, `19`=SafeAreaChanged |
| `4` | `UInt32` | `modifiers` | Bitmask: `1`=Shift, `2`=Ctrl, `4`=Alt, `8`=Meta |
| `8` | `Float` | `x` | Logical X (mouse), or `delta_x` (wheel), or `dpi_scale` (DpiChanged) |
| `12` | `Float` | `y` | Logical Y (mouse), or `delta_y` (wheel) |
| `16` | `UInt32` | `a` | `button` (0=Left, 1=Right, 2=Middle), `key_code`, `physical_width`, or UTF-32 codepoint |
| `20` | `UInt32` | `b` | `physical_height`, `is_repeat`, or `focused` (0/1) |
| `24` | `UInt64` | `timestamp_ns` | Monotonic timestamp for double-click / animation timing |

### 2.2 GPU Glyph Atlas upload and frame submission

```c
// Resize or create an atlas texture (format: 1 = R8_UNORM monochrome, 2 = BGRA8_UNORM).
int32_t joyeer_ui_atlas_create(
    int64_t window, uint32_t atlas_id,
    uint32_t width, uint32_t height, uint32_t format);

// Upload a dirty sub-rectangle of pixels into an existing atlas texture.
int32_t joyeer_ui_atlas_upload(
    int64_t window, uint32_t atlas_id,
    uint32_t x, uint32_t y, uint32_t width, uint32_t height,
    const uint8_t* pixels, int64_t pixels_len);

// Submit one complete frame to the GPU and present.
// Primitive buffers are packed arrays matching §3 layouts.
int32_t joyeer_ui_frame_submit(
    int64_t window,
    float clear_r, float clear_g, float clear_b, float clear_a,
    const uint8_t* quads, int64_t quad_count,
    const uint8_t* shadows, int64_t shadow_count,
    const uint8_t* mono_sprites, int64_t mono_count,
    const uint8_t* poly_sprites, int64_t poly_count);
```

> **Draw ordering note.** Each primitive carries an explicit `order: UInt32`
> z-layer key. The renderer either batches contiguous runs sharing primitive
> kind in ascending `order` (preserving exact painter's order across quads,
> shadows, and text) or issues indexed draw batches per batch header. M0 starts
> with painter-ordered runs of `(Shadows -> Quads -> MonochromeSprites)` per
> layer and adds an explicit batch command stream in M1 once interleaved
> overlays (popovers, scroll layers) require arbitrary interleaving.

### 2.3 Native text engine (`DirectWrite` / `CoreText`)

```c
// Create a native text engine handle (IDWriteFactory + system font collection).
int64_t joyeer_ui_text_create(void);
void joyeer_ui_text_destroy(int64_t engine);

// Resolve a font family name + weight (100..900) + style (0=Normal, 1=Italic)
// into a stable font_id (> 0). Empty family selects the system UI font.
int32_t joyeer_ui_text_resolve_font(
    int64_t engine,
    const uint8_t* family_utf8, int64_t family_len,
    uint32_t weight, uint32_t style);

// Shape a single UTF-8 line (no hard newlines) using OS font fallback.
// Writes line metrics into out_metrics_16b:
//   [0..4)  f32 advance_width   [4..8)  f32 ascent
//   [8..12) f32 descent         [12..16) f32 line_gap
// Writes up to max_glyphs * 24 bytes into out_glyphs (see layout below).
// Returns total glyph count (if > max_glyphs, caller grows buffer and retries),
// or < 0 on error.
int32_t joyeer_ui_text_shape_line(
    int64_t engine,
    int32_t font_id, float font_size_px, float dpi_scale,
    const uint8_t* text_utf8, int64_t text_len,
    uint8_t* out_metrics_16b,
    uint8_t* out_glyphs, int32_t max_glyphs);

// Rasterize one glyph into an 8-bit grayscale alpha bitmap at physical size.
// Writes 16-byte header into out_info_16b:
//   [0..4)  u32 bitmap_width    [4..8)  u32 bitmap_height
//   [8..12) i32 bearing_x       [12..16) i32 bearing_y
// Returns required byte size (width * height). If > out_pixels_cap, no pixels
// are written and caller retries with a larger buffer. Returns < 0 on error.
int32_t joyeer_ui_text_rasterize_glyph(
    int64_t engine,
    uint32_t font_face_id, uint32_t glyph_id,
    float font_size_px, float dpi_scale,
    uint8_t* out_info_16b,
    uint8_t* out_pixels, int32_t out_pixels_cap);
```

#### Shaped glyph wire layout (24 bytes, little-endian)

| Offset | Type | Field | Notes |
|---|---|---|---|
| `0` | `UInt32` | `font_face_id` | Concrete native face selected after OS fallback |
| `4` | `UInt32` | `glyph_id` | Font-local glyph index |
| `8` | `Float` | `x` | Pen X offset from line start (logical px) |
| `12` | `Float` | `y` | Baseline Y offset (logical px) |
| `16` | `Float` | `advance` | Horizontal advance (logical px) |
| `20` | `UInt32` | `utf8_offset` | Source UTF-8 byte offset (cluster mapping for hit testing / caret) |

---

## 3. GPU primitive wire layouts (GPUI-inspired)

Every primitive embeds its own `ContentMask` clip rectangle (`clip_x`, `clip_y`,
`clip_w`, `clip_h`, `clip_radius`) so clipping is evaluated in the fragment
shader without breaking GPU instancing batches. Colors use premultiplied linear
`RGBA` floats (`f32 x 4`). All struct sizes are multiples of 16 bytes for direct
`StructuredBuffer` / Metal buffer upload.

### 3.1 `Quad` (96 bytes)

Draws a filled rounded rectangle with per-corner radii, per-side border widths,
and analytical SDF anti-aliasing in one fragment shader.

| Offset | Type | Field |
|---|---|---|
| `0` | `Float[4]` | `bounds` (`x, y, width, height` in physical px) |
| `16` | `Float[4]` | `clip` (`x, y, width, height` in physical px) |
| `32` | `Float[4]` | `background` (`r, g, b, a`) |
| `48` | `Float[4]` | `border_color` (`r, g, b, a`) |
| `64` | `Float[4]` | `corner_radii` (`top_left, top_right, bottom_right, bottom_left`) |
| `80` | `Float[4]` | `border_widths` (`top, right, bottom, left`) |

### 3.2 `Shadow` (64 bytes)

Draws a single-pass analytical Gaussian blurred rounded-rectangle drop shadow
(Evan Wallace / GPUI erf approximation).

| Offset | Type | Field |
|---|---|---|
| `0` | `Float[4]` | `bounds` (`x, y, width, height` of the shadow caster) |
| `16` | `Float[4]` | `clip` (`x, y, width, height`) |
| `32` | `Float[4]` | `color` (`r, g, b, a`) |
| `48` | `Float[2]` | `corner_radius`, `blur_radius` |
| `56` | `Float[2]` | `offset_x`, `offset_y` |

### 3.3 `MonochromeSprite` (64 bytes)

Draws one glyph (or monochrome icon) sampled from the `R8_UNORM` Glyph Atlas.

| Offset | Type | Field |
|---|---|---|
| `0` | `Float[4]` | `bounds` (`x, y, width, height` in physical px) |
| `16` | `Float[4]` | `clip` (`x, y, width, height`) |
| `32` | `Float[4]` | `uv_bounds` (`u0, v0, u1, v1` normalized atlas UVs) |
| `48` | `Float[4]` | `color` (`r, g, b, a`) |

### 3.4 `PolychromeSprite` (64 bytes)

Draws an RGBA image or color emoji tile sampled from a `BGRA8_UNORM` atlas.

| Offset | Type | Field |
|---|---|---|
| `0` | `Float[4]` | `bounds` (`x, y, width, height` in physical px) |
| `16` | `Float[4]` | `clip` (`x, y, width, height`) |
| `32` | `Float[4]` | `uv_bounds` (`u0, v0, u1, v1` normalized atlas UVs) |
| `48` | `Float[4]` | `tint` (`r, g, b, a`, default `1, 1, 1, 1`) |

---

## 4. Pure-Joyeer GPU Glyph Atlas contract (`UI.Text`)

- **Atlas key**: `(font_face_id: UInt32, glyph_id: UInt32, size_quarter_px: UInt32)`
  where `size_quarter_px` quantizes `font_size_px * dpi_scale` to 0.25 px steps.
- **Packing**: 2D Shelf (Skyline) allocator over a `2048 x 2048` `R8_UNORM`
  atlas with a 1-pixel transparent gutter between tiles to prevent bilinear
  bleeding.
- **Dirty upload**: newly rasterized glyphs are uploaded immediately via
  `joyeer_ui_atlas_upload` (sub-rect update), not full-texture re-upload.
- **Eviction**: if the atlas fills, clear the atlas table and re-pack active
  glyphs on the next frame (simple, deterministic, bounded memory).

---

## 5. Pure-Joyeer Flexbox engine contract (`UI.Layout`)

### 5.1 Storage model

`LayoutTree` uses Structure-of-Arrays (SoA) indexed by `NodeId(index: Int)` so
mutable passes touch disjoint arrays cleanly under Joyeer's Law of Exclusivity
([§4.4](../../specs/04-memory.md#44-the-law-of-exclusivity)):

- `styles: [FlexStyle]`
- `firstChild: [Int]` (`-1` when none)
- `nextSibling: [Int]` (`-1` when last)
- `results: [LayoutRect]` (`x, y, width, height` relative to window root)

### 5.2 Supported V1 properties

| Property | Values |
|---|---|
| `direction` | `Row`, `Column` |
| `position` | `Relative`, `Absolute` |
| `width`, `height`, `minWidth`, `minHeight`, `maxWidth`, `maxHeight` | `Auto`, `Px(Float)`, `Percent(Float)` |
| `flexGrow`, `flexShrink` | `Float` (default `0.0`, `1.0`) |
| `flexBasis` | `Auto`, `Px(Float)`, `Percent(Float)` |
| `gap` | `Float` (main-axis gap between relative children) |
| `padding`, `margin`, `inset` | `Edges(top, right, bottom, left)` in `Float` (`border-box` sizing) |
| `justify` | `Start`, `Center`, `End`, `SpaceBetween`, `SpaceAround` |
| `alignItems` / `alignSelf` | `Stretch`, `Start`, `Center`, `End` (+ `Auto` on `alignSelf`) |

### 5.3 Algorithm passes

1. **Resolve definite sizes & leaf measurement**: compute inner available width/height;
   for text/image leaf nodes, invoke the measure function with
   `(nodeId, availableWidth: Float?, availableHeight: Float?) -> Size`.
2. **Main-axis flex distribution**: sum `flexBasis` + margins + gaps; distribute
   positive free space by `flexGrow` or deficit by `flexShrink`, clamping each
   child against `min`/`max` iteratively until frozen.
3. **Cross-axis sizing & alignment**: resolve `Stretch` or intrinsic cross size,
   then position relative children along main (`justify`) and cross (`align`)
   axes.
4. **Absolute children**: position against the parent's padding box using
   `inset` without affecting sibling flow.
5. **Physical pixel rounding**: round final window-space edges
   `round(pos * dpi_scale) / dpi_scale` so adjacent boxes never show 1px cracks
   or blurry borders.

---

## 6. Declarative UI & State contract (`UI`)

### 6.1 Unidirectional data flow (TEA)

Applications provide:
- `State` — plain value `struct` holding domain state;
- `Action` — plain `enum` describing user or async events;
- `update(state: inout State, action: Action): Command<Action>` (or `Void`
  overload/wrapper for pure synchronous apps);
- `view(state: State): Element<Action>` — pure function returning the
  declarative view tree.

### 6.2 React-style typed styles

```joyeer
public enum Style {
    Width(Length),
    Height(Length),
    MinWidth(Length),
    MinHeight(Length),
    MaxWidth(Length),
    MaxHeight(Length),
    Padding(Float),
    PaddingXY(horizontal: Float, vertical: Float),
    Margin(Float),
    Gap(Float),
    FlexDirection(FlexDirection),
    FlexGrow(Float),
    FlexShrink(Float),
    Justify(JustifyContent),
    Align(AlignItems),
    Background(Color),
    Color(Color),
    FontSize(Float),
    FontWeight(FontWeight),
    CornerRadius(Float),
    Border(width: Float, color: Color),
    Shadow(blur: Float, offsetY: Float, color: Color),
    Hover([Style]),
    Transition(ms: Int),
    Group([Style]),
}
```

Styles apply in array order (later entries override earlier ones). `.Group`
flattens reusable style lists. `.Hover` and `.Transition` are evaluated in the
retained arena at frame rate without firing application `Action`s.

### 6.3 Retained Arena, identity, and `Memo`

- Each frame, `reconcile(previous: inout RetainedTree, next: Element<A>)`
  matches nodes by structural position plus optional explicit `.key(id:)` /
  `.id(key:)`.
- Matched nodes preserve framework-owned ephemeral state: `ScrollView` scroll
  offset, `TextField` caret/selection/IME preedit, active focus, and
  in-progress style transition interpolation.
- `Memo(id:, value: T, build:)` (where `T: Equatable`) caches the previously
  built subtree and skips rebuilding and diffing whenever `value == cached`.

### 6.4 Async side effects (`Command<Action>`)

`Command<Action>` models background work without shared mutable state:
- `Command.none()` — no side effect.
- `Command.perform(input:, work:, onDone:)` — moves `input` into a Joyeer
  `spawn` task, runs `work`, sends the result over a `Channel`, and calls
  `joyeer_ui_window_wake_up` so the main loop dispatches the resulting `Action`
  on the next iteration.
