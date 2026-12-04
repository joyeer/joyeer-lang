# Desktop UI M2 TEA Counter Demo

Interactive Elm/TEA counter app for [plan 0017](../../docs/plan/0017-desktop-ui-framework.md)
Phase 2 (M2), demonstrating:

- Unidirectional data flow (`CounterState`, `CounterAction`, `update`, `view`, `UI.runApp`)
- Typed `Style` lists with `.Group`, `.Hover`, and 120fps `.Transition`
- Pure-function `VStack`, `HStack`, `Text`, `Button`, and `Checkbox` controls
- Xilem-style retained arena preserving hover transitions at 0% idle CPU when quiescent

## Build and run

```powershell
.\out\build\arm64-debug\bin\fern.exe run `
    --compiler .\out\build\arm64-debug\bin\joyeer.exe `
    --manifest-path example\ui-m2-counter\project.toml
```
