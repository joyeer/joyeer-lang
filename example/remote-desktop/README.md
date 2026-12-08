# Joyeer macOS RDP Server (`example/remote-desktop`)

Low-latency macOS Remote Desktop (RDP) server built in Joyeer for Windows
built-in **Remote Desktop Connection (`mstsc.exe`)**
([plan 0019](../../docs/plan/0019-windows-macos-remote-desktop.md)).

## Module layout

| Directory | Module | Role |
|---|---|---|
| `hal/` | `remote_desktop.host.hal` | Thin macOS Objective-C HAL (`ScreenCaptureKit` aspect-fit capture, `VideoToolbox` low-latency H.264/HEVC encode & decode, `CGVirtualDisplay`, `CGEventPost`, HiDPI `NSCursor`, `NSPasteboard`) with noncopyable `deinit` Joyeer wrappers |
| `rdp/tls/` | `remote_desktop.rdp.tls` | Non-blocking TCP + OpenSSL 3 STARTTLS (`TLS 1.2/1.3`) with in-memory self-signed RSA-2048 X.509 v3 certificate |
| `rdp/protocol/` | `remote_desktop.rdp.wire` | Pure-Joyeer `[MS-RDPBCGR]` + `[MS-RDPEDYC]` + `[MS-RDPEGFX]` AVC420 (ZGFX `0x04`) + `[MS-RDPEUDP]` over `System.udp*` + XT scancode keymap, clipboard echo suppression, and resize debouncing |
| `rdp/session/` | `remote_desktop.rdp.session` | Live macOS RDP session wiring TLS, `[MS-RDPEGFX]` AVC420 VideoToolbox H.264 streaming, `CAPSTYPE_LARGE_POINTER` HiDPI hardware cursors, and `CGEventPost` input |
| `rdp/server/` | `remote_desktop.rdp.server` | macOS RDP Server executable (`remote-desktop-rdp-server`) for Windows `mstsc.exe` |
| `tests/rdp_wire/` | `remote_desktop.rdp.wire.tests` | Portable pure-Joyeer unit tests (TPKT/X.224, MCS, EGFX/ZGFX, scancode/ergonomics, and `[MS-RDPEUDP]` loopback over `System.udp*`) |
| `tests/rdp_e2e/` | `remote_desktop.rdp.e2e` | macOS ARM64 E2E test (real TCP + OpenSSL 3 TLS + `[MS-RDPBCGR]` + `[MS-RDPEGFX]` AVC420 hardware H.264 encode/decode + dynamic resize + Fast-Path input) |

## Quick start: Connect from Windows `mstsc.exe` to macOS

1. Build the macOS HAL + TLS archives and the Release RDP server binary:

```text
cmake -S example/remote-desktop -B out/build/remote-desktop-hal -G Ninja
cmake --build out/build/remote-desktop-hal
out/build/macos-release/bin/fern build --release --manifest-path example/remote-desktop/rdp/server/project.toml
```

2. Run the macOS RDP server (grant **Screen Recording** and **Accessibility**
   permissions to your terminal in macOS System Settings -> Privacy & Security):

```text
example/remote-desktop/rdp/server/target/release/remote_desktop-rdp-server/build-1/remote-desktop-rdp-server \
  --bind 0.0.0.0 --port 3389 --fps 60 --bitrate 16000000 --keymap productivity
```

3. On Windows, open **Remote Desktop Connection (`mstsc.exe`)**, enter
   `<mac-ip>:3389`, accept the self-signed TLS certificate prompt, and connect
   directly to your Mac.

## Running tests

Portable pure-Joyeer RDP + `[MS-RDPEUDP]` wire tests (macOS, Windows, Linux):

```text
out/build/<preset>/bin/fern test --workspace example/remote-desktop/workspace.toml
```

macOS ARM64 hardware VideoToolbox + TLS + RDP EGFX AVC420 E2E tests:

```text
out/build/macos-debug/bin/fern test --manifest-path example/remote-desktop/tests/rdp_e2e/project.toml
```
