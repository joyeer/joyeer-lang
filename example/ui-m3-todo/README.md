# UI M3 Demo — Declarative Todo App

Interactive desktop Todo application demonstrating Joyeer UI Phase 3 (M3)
SwiftUI + React authoring ergonomics:

- Trailing `@collect` blocks (`UI.VStack { ... }`, `UI.HStack { ... }`, `UI.Card { ... }`, `UI.ScrollView { ... }`)
- Inline `for`, `if`, and `match` control flow directly inside UI trees
- Native string interpolation (`"\(remaining) items left"`) and rvalue `consume` elision
- Keyed reconciliation (`key: "todo-\(item.id)"`), 120fps hover transitions, and 0%-CPU idle waiting

## Build and run

From a repository build with `-DJOYEER_BUILD_UI=ON`:

```text
fern run --release --manifest-path example/ui-m3-todo/project.toml
```

Press **Esc** or close the window to exit.
