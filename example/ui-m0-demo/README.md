# Desktop UI M0 GPU Demo

Interactive Windows GPU demo for [plan 0017](../../docs/plan/0017-desktop-ui-framework.md)
Phase 0 (M0), exercising:

- Per-Monitor V2 DPI-aware Win32 window and DXGI/D3D11 swapchain (`sokol_gfx`)
- Instanced anti-aliased rounded `Quad`s with per-side borders and per-primitive
  `ContentMask` clipping
- Analytical Gaussian blurred rounded-rectangle `Shadow`s
- Hover highlight, left-click card selection, live resize/DPI response, Spacebar
  cross-thread `spawn` + `WakeHandle.wakeUp()`, 0%-CPU idle waiting, and clean
  close (Escape or window close button)

## Build and run

Configure Joyeer with `-DJOYEER_BUILD_UI=ON` (Windows MSVC Developer shell):

```powershell
cmake --preset arm64-debug -DJOYEER_BUILD_UI=ON
cmake --build --preset arm64-debug
.\out\build\arm64-debug\bin\fern.exe run `
    --compiler .\out\build\arm64-debug\bin\joyeer.exe `
    --manifest-path example\ui-m0-demo\project.toml
```

(Use `x64-debug` on x64 hosts.)
