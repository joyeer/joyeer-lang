# Joyeer iOS & iPadOS Todo Sample (`example/ui-ios-todo`)

A pure-Joyeer UI application running on iPhone and iPad using `lib/UI/`
(`Element<A>`, `@collect`, `RetainedTree`, pure-Joyeer Flexbox, GPU Glyph
Atlas, `sokol_gfx` Metal, CoreText, and UIKit).

## Build for iOS Simulator (iPhone & iPad)

```bash
python3 scripts/build_ios_app.py \
  --build-dir out/build/macos-debug \
  --app-dir example/ui-ios-todo \
  --sdk iphonesimulator \
  --out-dir out/ios-todo
```

## Build for iPhone / iPad Device (`iphoneos` ARM64)

```bash
python3 scripts/build_ios_app.py \
  --build-dir out/build/macos-debug \
  --app-dir example/ui-ios-todo \
  --sdk iphoneos \
  --configuration release \
  --out-dir out/ios-todo
```

## Launch on Simulator

```bash
xcrun simctl boot "iPhone 17 Pro"
xcrun simctl install booted out/ios-todo/JoyeerTodo-iphonesimulator.app
xcrun simctl launch booted org.joyeer.todo
```
