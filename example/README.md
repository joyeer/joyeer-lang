# Examples

Larger Joyeer programs than the single-file samples in
[`skills/joyeer/examples/`](../skills/joyeer/examples/README.md). Each example
is its own fern project with a `project.toml`, and none is a member of the root
workspace, so building the compiler and running CTest never depends on them.

| Example | What it shows | Status |
|---|---|---|
| [`web-server/`](web-server/README.md) | A web server that serves a directory of Markdown files, with a pool of worker tasks fed through channels | Uses the provisional [TCP API](../specs/18-host.md#186-tcp-networking); verified on Windows and Linux, with macOS validation pending |
| [`ui-m0-demo/`](ui-m0-demo/README.md) | Phase 0 (M0) Windows GPU window rendering rounded `Quad`s, borders, `ContentMask` clipping, and analytical `Shadow`s over `sokol_gfx` (D3D11) | Optional (`-DJOYEER_BUILD_UI=ON`); Windows M0 verified |
| [`ui-m1-demo/`](ui-m1-demo/README.md) | Phase 1 (M1) responsive Flexbox sidebar + card dashboard with DirectWrite mixed Latin/CJK text shaping and GPU Glyph Atlas (`MonochromeSprite`) | Optional (`-DJOYEER_BUILD_UI=ON`); Windows M1 verified |
| [`ui-m2-counter/`](ui-m2-counter/README.md) | Phase 2 (M2) interactive TEA Counter using `UI.runApp`, `Style` (`.Group`/`.Hover`/`.Transition`), `Button`, and `Checkbox` | Optional (`-DJOYEER_BUILD_UI=ON`); Windows M2 verified |
| [`ui-m2-file-viewer/`](ui-m2-file-viewer/README.md) | Phase 2 (M2) async repository file viewer loading UTF-8 files via `spawn` + `System.readFileUtf8` + `UI.AppTasks` into a scrollable `UI.ScrollView` | Optional (`-DJOYEER_BUILD_UI=ON`); Windows M2 verified |
| [`ui-m3-todo/`](ui-m3-todo/README.md) | Phase 3 (M3) declarative Todo app using `@collect` trailing blocks, inline `for`/`if`/`match`, string interpolation, and rvalue `consume` elision | Optional (`-DJOYEER_BUILD_UI=ON`); Windows M3 verified |
| [`ui-m3-settings/`](ui-m3-settings/README.md) | Phase 3 (M3) multi-tab Settings app using inline `match` inside `@collect` blocks, live themes/typography controls, and `UI.mapAction` composition | Optional (`-DJOYEER_BUILD_UI=ON`); Windows M3 verified |
| [`remote-desktop/`](remote-desktop/README.md) | Low-latency Windows-to-macOS remote desktop transport (`JRDP` v1 codec, 1,200B MTU video reassembler with `REQUEST_IDR`, reliable SACK control channel, and session/RTT tracking over `System` UDP) | Uses the provisional [UDP API](../specs/18-host.md#1810-udp-networking); Phase 1 protocol verified on Windows x64 |
