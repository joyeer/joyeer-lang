# Desktop UI M1 Flexbox + Native Text Demo

Interactive Windows GPU demo for [plan 0017](../../docs/plan/0017-desktop-ui-framework.md)
Phase 1 (M1), exercising:

- Pure-Joyeer flat SoA Flexbox layout (`UI.LayoutTree`, responsive sidebar +
  flex-growing main area + nested card rows + absolute-positioned status badge
  + DPI physical pixel edge rounding)
- Native DirectWrite text shaping with OS font fallback (mixed Latin + CJK)
- Pure-Joyeer 2048×2048 2D Shelf GPU Glyph Atlas (`R8_UNORM` sub-rect upload)
  and instanced `MonochromeSprite` rendering alongside `Quad` and `Shadow`
- Hover highlight, clickable sidebar navigation, live window resize / Per-Monitor
  DPI relayout, 0%-CPU idle waiting, and clean close (Escape or close button)

## Build and run

Configure Joyeer with `-DJOYEER_BUILD_UI=ON` (Windows MSVC Developer shell):

```powershell
cmake --preset arm64-debug -DJOYEER_BUILD_UI=ON
cmake --build --preset arm64-debug
.\out\build\arm64-debug\bin\fern.exe run `
    --compiler .\out\build\arm64-debug\bin\joyeer.exe `
    --manifest-path example\ui-m1-demo\project.toml
```

(Use `x64-debug` on x64 hosts.)
