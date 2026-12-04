# Desktop UI M2 Async File Viewer Demo

Interactive async repository file viewer for
[plan 0017](../../docs/plan/0017-desktop-ui-framework.md) Phase 2 (M2),
demonstrating:

- Non-blocking background file reads via Joyeer `spawn` + `System.readFileUtf8`
  + `UI.AppTasks` + SPSC `Channel` + `WakeHandle.completeTask`
- Retained `UI.ScrollView` with clipped hit testing, mouse-wheel scrolling, and
  scrollbar thumb
- Declarative TEA architecture (`FileState`, `FileAction`, `update`, `view`, `UI.runApp`)

## Build and run

Run from the repository root so relative documentation paths resolve cleanly:

```powershell
.\out\build\arm64-debug\bin\fern.exe run `
    --compiler .\out\build\arm64-debug\bin\joyeer.exe `
    --manifest-path example\ui-m2-file-viewer\project.toml
```
