# Joyeer Remote Desktop (`example/remote-desktop`)

Low-latency Windows-to-macOS remote desktop built in pure Joyeer over
`System` IPv4 UDP ([plan 0019](../../docs/plan/0019-windows-macos-remote-desktop.md)).

## Module layout

| Directory | Module | Role |
|---|---|---|
| `protocol/` | `remote_desktop.transport` | Wire codec (`JRDP` v1), 1,200-byte MTU video fragmentation/reassembly, IDR recovery, reliable ordered control channel, session/RTT tracking, and `UdpEndpoint` |
| `tests/protocol/` | `remote_desktop.transport.tests` | Deterministic unit tests (simulated loss/reordering) and real loopback UDP tests |
| `host/` *(Phase 2)* | `remote_desktop.host` | macOS host pipeline + thin ObjC++ HAL (`ScreenCaptureKit`, `VideoToolbox`, `CGVirtualDisplay`, `CGEventPost`) |
| `client/` *(Phase 2)* | `remote_desktop.client` | Windows client pipeline + thin C++/Win32/D3D11 HAL (`D3D11VA`/`Media Foundation`, Raw Input, hardware cursor) |

## Running protocol tests

From the repository root (after building `fern` with CMake):

```text
out/build/<preset>/bin/fern test --workspace example/remote-desktop/workspace.toml
```
