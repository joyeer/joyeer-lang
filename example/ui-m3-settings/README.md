# UI M3 Demo — Multi-Tab Settings App

Interactive multi-tab desktop Settings application demonstrating Joyeer UI
Phase 3 (M3) ergonomics:

- Inline `match state.tab { ... }` inside `@collect` trailing blocks
- Sub-component action composition via `UI.mapAction`
- Live theme palette switching, density/font-scale selectors, and checkboxes
- Native string interpolation and rvalue `consume` elision

## Build and run

From a repository build with `-DJOYEER_BUILD_UI=ON`:

```text
fern run --release --manifest-path example/ui-m3-settings/project.toml
```

Press **Esc** or close the window to exit.
