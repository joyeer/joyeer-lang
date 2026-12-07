# Joyeer Remote Desktop (`example/remote-desktop`)

Low-latency Windows-to-macOS remote desktop built in pure Joyeer over
`System` IPv4 UDP ([plan 0019](../../docs/plan/0019-windows-macos-remote-desktop.md)).

## Module layout

| Directory | Module | Role |
|---|---|---|
| `rdp/tls/` | `remote_desktop.rdp.tls` | TCP + STARTTLS (OpenSSL 3 TLS 1.2/1.3 with in-memory self-signed RSA-2048 X.509 cert) for Windows `mstsc.exe` (`PROTOCOL_SSL`) |
| `rdp/protocol/` | `remote_desktop.rdp.wire` | Pure-Joyeer `[MS-RDPBCGR]` (TPKT, X.224, MCS BER/PER, GCC, Licensing, DemandActive, Fast-Path Input/Output, XT Scancode→macOS keymap) + `[MS-RDPEDYC]` + `[MS-RDPEGFX]` AVC420 H.264 |
| `rdp/session/` | `remote_desktop.rdp.session` | Live macOS RDP session wiring TLS, `[MS-RDPEGFX]` AVC420 VideoToolbox H.264 streaming, Fast-Path hardware cursor, and `CGEventPost` input |
| `rdp/server/` | `remote_desktop.rdp.server` | **v1 macOS RDP Server executable (`remote-desktop-rdp-server`)** — connect directly from Windows Remote Desktop Connection (`mstsc.exe`) |
| `tests/rdp_e2e/` | `remote_desktop.rdp.e2e` | End-to-end loopback TCP + TLS + `[MS-RDPBCGR]` + `[MS-RDPEGFX]` AVC420 hardware H.264 encode/decode test suite |
| `protocol/` | `remote_desktop.transport` | Custom JRDP v1 UDP transport & ergonomics library (`VideoNack`, 1-RTT NACK cache, AIMD bitrate, SACK control, keymap, clipboard, resize) |
| `tests/protocol/` | `remote_desktop.transport.tests` | Deterministic unit tests (simulated loss/reordering, NACK, bitrate AIMD, keymap/clipboard/resize) and real loopback UDP tests |
| `host/hal/` | `remote_desktop.host.hal` | Thin macOS Objective-C HAL (`ScreenCaptureKit`, `VideoToolbox` low-latency H.264/HEVC Annex-B encode/decode, `CGVirtualDisplay`, `CGEventPost`, `NSCursor` polling, `NSPasteboard`) with noncopyable `deinit` Joyeer wrappers |
| `host/` | `remote_desktop.host` | Custom JRDP UDP macOS host executable (`remote-desktop-host`) |
| `client/hal/` | `remote_desktop.client.hal` | Thin Windows C++20 HAL (Win32 + Raw Input, D3D11 + DXGI SwapChain, Media Foundation / D3D11VA hardware decode, `CreateIconIndirect` hardware cursor, Win32 UTF-8 clipboard) |
| `client/` | `remote_desktop.client` | Custom JRDP UDP Windows client executable (`remote-desktop-client`) |
| `tests/macos_e2e/` | `remote_desktop.macos.e2e` | macOS ARM64 hardware VideoToolbox H.264 & HEVC encode/decode, dynamic resize, 1-RTT NACK, hardware IDR, and loopback UDP E2E test suite |

## Quick start (v1): Connect from Windows `mstsc.exe` to macOS

1. Build the macOS HAL + TLS archives and the RDP server binary (Release):

```text
cmake -S example/remote-desktop -B out/build/remote-desktop-hal -G Ninja
cmake --build out/build/remote-desktop-hal
out/build/macos-release/bin/fern build --release --manifest-path example/remote-desktop/rdp/server/project.toml
```

2. Run the macOS RDP server (grant **Screen Recording** and **Accessibility** permissions to your terminal in macOS System Settings -> Privacy & Security):

```text
example/remote-desktop/rdp/server/target/release/remote_desktop-rdp-server/build-1/remote-desktop-rdp-server \
  --bind 0.0.0.0 --port 3389 --fps 60 --bitrate 16000000 --keymap productivity
```

3. On Windows, open **Remote Desktop Connection (`mstsc.exe`)**, enter `<mac-ip>:3389`, accept the self-signed TLS certificate prompt, and connect directly to your Mac!

Run the automated RDP + TLS + EGFX AVC420 E2E test:

```text
out/build/macos-debug/bin/fern test --manifest-path example/remote-desktop/tests/rdp_e2e/project.toml
```

## Building and testing

### 1. Pure-Joyeer protocol unit tests (Windows, macOS, Linux)

```text
out/build/<preset>/bin/fern test --workspace example/remote-desktop/workspace.toml
```

### 2. macOS Host HAL, host executable, and hardware VideoToolbox E2E tests

```text
cmake -S example/remote-desktop -B out/build/remote-desktop-hal -G Ninja
cmake --build out/build/remote-desktop-hal
out/build/macos-debug/bin/fern build --manifest-path example/remote-desktop/host/project.toml
out/build/macos-debug/bin/fern test --manifest-path example/remote-desktop/tests/macos_e2e/project.toml
```

Run the macOS host:

```text
example/remote-desktop/host/target/debug/remote_desktop-host/build-1/remote-desktop-host \
  --bind 0.0.0.0 --port 47990 --codec h264 --keymap productivity --virtual-display
```

### 3. Windows Client HAL and client executable (from an MSVC Developer shell)

```text
cmake -S example/remote-desktop -B out/build/remote-desktop-hal -G Ninja
cmake --build out/build/remote-desktop-hal
out\build\x64-debug\bin\fern build --manifest-path example/remote-desktop/client/project.toml
```

Connect to the macOS host over LAN/Tailscale:

```text
remote-desktop-client --host <macos-ip> --port 47990 --width 1920 --height 1080 --codec h264
```
