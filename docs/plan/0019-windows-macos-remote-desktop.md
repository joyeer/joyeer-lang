# 0019: macOS RDP server for Windows `mstsc.exe` in Joyeer

- Status: in progress (updated 2026-12-08)
- Decisions: builds on
  [0015](../decisions/0015-noncopyable-and-linear-types.md) (noncopyable
  `deinit` resource owners),
  [0018](../decisions/0018-tasks.md) and
  [0019](../decisions/0019-channels.md) (`spawn` tasks and bounded channels),
  [0029](../decisions/0029-contracts-and-owned-host-resources.md) (monotonic
  nanosecond clocks and owned host handles),
  [0033](../decisions/0033-native-library-names.md) (logical native libraries),
  [0043](../decisions/0043-ui-platform-hal-and-scene-abi.md) (Platform HAL C
  ABI handle and byte-buffer polling pattern), and
  [0050](../decisions/0050-udp-networking.md) (provisional IPv4 UDP networking
  in `System`).
- Spec: [§18.8 Clocks](../../specs/18-host.md#188-clocks),
  [§18.10 UDP networking](../../specs/18-host.md#1810-udp-networking),
  [§19 C interoperation](../../specs/19-c-interop.md),
  [§21 Concurrency](../../specs/21-concurrency.md)

## Goal

Build a low-latency, 60 fps **macOS RDP server** in Joyeer
(`remote-desktop-rdp-server`) that Windows users connect to directly with
built-in **Remote Desktop Connection (`mstsc.exe`)** — no custom Windows client
is needed or maintained.

The server implements the Microsoft RDP protocol stack in pure Joyeer
(`[MS-RDPBCGR]`, `[MS-RDPEDYC]`, `[MS-RDPEGFX]` AVC420/AVC444, and
`[MS-RDPEUDP]` / `[MS-RDPEMT]` UDP multitransport over `System.udp*`), keeping
only OS-mandated macOS capture/encode/input APIs and OpenSSL TLS/DTLS behind
thin handle-and-buffer C ABI shims modeled after `lib/UI/PlatformHAL/`.
Capture-to-encode on macOS stays GPU-local (`ScreenCaptureKit` `IOSurface` ->
`VideoToolbox`), so Joyeer handles only compact compressed video frames and
control PDUs without GC pauses.

```text
macOS RDP Server (Joyeer)                           Windows Client (built-in)
+-----------------------------------------+         +-----------------------------------+
| Thin macOS ObjC HAL (C ABI: handles)    |         | Windows Remote Desktop Connection |
| - ScreenCaptureKit + CGVirtualDisplay   |         |           (mstsc.exe)             |
| - VideoToolbox (H.264 low-latency)      |         | - Hardware D3D11VA AVC420/444 dec |
| - CGEventPost + NSCursor + NSPasteboard |         | - Native HW cursor + Raw Input    |
+-----------------------------------------+         | - Clipboard + DisplayControl DVC  |
                     ^                              +-----------------------------------+
                     | C ABI                                         ^
                     v                                               |
+-----------------------------------------+                          |
| Joyeer RDP Server Core                  |   TCP 3389 (TLS 1.2/1.3) |
| - [MS-RDPBCGR] TPKT/X.224/MCS/GCC/Caps  |<------------------------>+
| - [MS-RDPEDYC] + [MS-RDPEGFX] AVC420    |                          |
| - [MS-RDPEUDP] + [MS-RDPEMT] over       |   UDP 3389 (System.udp*) |
|   System.udp* + OpenSSL DTLS/TLS        |<------------------------>+
| - spawn + bounded channel pipeline      |
+-----------------------------------------+
```

## Architecture summary

### Pure-Joyeer macOS RDP server core (`example/remote-desktop/rdp/`)

- **Standard RDP control & graphics stack (`remote_desktop.rdp.wire`, `remote_desktop.rdp.session`):**
  - `[MS-RDPBCGR]` over TCP 3389 + STARTTLS (`PROTOCOL_SSL`): TPKT, X.224
    (Cookie + `RDP_CORRELATION_INFO` + `RDP_NEG_RSP`/`RDP_NEG_FAILURE`), MCS
    BER/PER + T.124 GCC (`CS_CORE`/`CS_NET`/`SC_CORE`/`SC_SECURITY`/`SC_NET`),
    Licensing (`STATUS_VALID_CLIENT`), `DemandActive` / `ConfirmActive`
    capabilities (`CAPSTYPE_LARGE_POINTER`, `CAPSTYPE_SURFACE_COMMANDS`,
    `CAPSTYPE_FONT`), Connection Finalization, and Fast-Path Input/Output.
  - `[MS-RDPEDYC]` (`drdynvc`) + `[MS-RDPEGFX]` (`Microsoft::Windows::RDS::Graphics`)
    carrying hardware `VideoToolbox` Annex-B H.264 frames via
    `RDPGFX_CODECID_AVC420` (and future `AVC444`) inside ZGFX
    (`PACKET_COMPR_TYPE_RDP8`) framing with in-flight frame-ACK pacing.
  - **UDP multitransport over `System.udp*` (`[MS-RDPEUDP]` + `[MS-RDPEMT]`):**
    negotiate UDP port 3389 via `SC_MULTITRANSPORT` (`0x0C08`) and
    `Server Initiate Multitransport Request PDU` (`UDPFECR` / `UDPFECL`), run
    pure-Joyeer `[MS-RDPEUDP]` SYN/SYN-ACK/ACK, sequence tracking, RLE ACK
    vectors, and congestion control over `System.UdpSocket` with OpenSSL
    TLS/DTLS framing so `[MS-RDPEGFX]` streams without TCP head-of-line
    blocking.
- **Concurrency and ownership:**
  - Dedicated capture/encode `spawn` task connected via a bounded `channel` to
    the RDP session loop; noncopyable `deinit` structs own sockets, TLS
    connections, `ScreenCaptureKit` streams, `VideoToolbox` sessions, and
    `CGVirtualDisplay` instances.
- **Desktop ergonomics for Windows `mstsc.exe`:**
  1. *Local hardware cursor:* hide cursor in `ScreenCaptureKit`, poll
     `NSCursor` scaled to the rendered HiDPI ratio (`CAPSTYPE_LARGE_POINTER` up
     to 60×60), and push Fast-Path `PTR_NEW` updates.
  2. *Exact coordinate mapping & dynamic resolution:* map `mstsc.exe` pointer
     coordinates through the inverse of `ScreenCaptureKit`'s aspect-fit
     `destinationRect`, then add `[MS-RDPEDISP]` (`DisplayControl`) +
     `CGVirtualDisplay` for zero-letterbox dynamic window resize and HiDPI.
  3. *Input & clipboard:* map Windows XT Set-1 scancodes with configurable
     `Productivity` (`Ctrl`→`Cmd`, `Win`→`Ctrl`, `Alt`→`Opt`) or `Direct`
     modes, plus bidirectional UTF-8 clipboard over `[MS-RDPECLIP]` (`cliprdr`).

### Thin macOS native HAL boundaries (§19 C ABI)

- **macOS Media & Input HAL (`example/remote-desktop/hal/`):** `ScreenCaptureKit`
  (`IOSurface` zero-copy into `VideoToolbox` low-latency H.264/HEVC with
  B-frames disabled, cached-frame on-demand IDR, and dynamic bitrate),
  `CGVirtualDisplay` for dynamic sizing, `CGEventPost` for mouse/keyboard/
  Unicode injection, `NSCursor` HiDPI bitmap polling, `NSPasteboard` clipboard
  access, and a `VideoToolbox` hardware decoder for macOS loopback E2E tests.
- **macOS TLS/DTLS Transport Shim (`example/remote-desktop/rdp/tls/`):**
  non-blocking TCP + OpenSSL 3 STARTTLS (`TLS 1.2/1.3`) with an in-memory
  self-signed RSA-2048 X.509 v3 certificate (`serverAuth`, `keyUsage`,
  `basicConstraints`), to be extended with memory-BIO DTLS/TLS for
  `[MS-RDPEUDP]` multitransport.

## Definition of done

- `System` IPv4 UDP (§18.10) passes native loopback and link tests on Windows,
  Linux, and macOS.
- Pure-Joyeer RDP wire & UDP protocol tests (`remote_desktop.rdp.wire.tests`)
  and macOS hardware VideoToolbox E2E tests (`remote_desktop.rdp.e2e`) pass in
  Debug and Release with zero runtime allocation leaks.
- Built-in Windows `mstsc.exe` connects to `remote-desktop-rdp-server` on macOS
  at 60 fps over LAN/Tailscale with hardware H.264 streaming, crisp HiDPI
  display and cursor alignment, responsive keyboard/mouse control,
  bidirectional clipboard (`[MS-RDPECLIP]`), dynamic resize (`[MS-RDPEDISP]`),
  and `[MS-RDPEUDP]` / `[MS-RDPEMT]` UDP transport over `System.udp*`.

## Current state

- **Implemented and verified:**
  - Provisional IPv4 UDP in `System` (`specs/18-host.md` §18.10,
    [decision 0050](../decisions/0050-udp-networking.md)) verified on Windows
    x64 and macOS ARM64 Debug/Release (`SystemTests`, `E2EUdpO0`, `E2EUdpO2`),
    plus 60 fps UDP loopback benchmark
    (`benchmark/workloads/udp_remote_desktop.joyeer`).
  - **macOS RDP Server (`example/remote-desktop/`):**
    - `remote_desktop.rdp.wire` (`rdp/protocol/`): pure-Joyeer `[MS-RDPBCGR]`,
      `[MS-RDPEDYC]`, `[MS-RDPEGFX]` AVC420 (ZGFX `0x04`), `[MS-RDPEUDP]` wire
      codec + `RdpUdpEndpoint` over `System.udp*`, XT scancode→macOS keymap,
      `ClipboardSyncState`, and `ResizeController`.
    - `remote_desktop.rdp.tls` (`rdp/tls/`): non-blocking OpenSSL 3 STARTTLS
      transport with self-signed X.509 v3 cert.
    - `remote_desktop.host.hal` (`hal/`): macOS Objective-C HAL
      (`ScreenCaptureKit`, `VideoToolbox` H.264/HEVC, `CGVirtualDisplay`,
      `CGEventPost`, `NSCursor` HiDPI, `NSPasteboard`, and `VideoToolbox`
      decoder for E2E).
    - `remote_desktop.rdp.session` & `remote-desktop-rdp-server`
      (`rdp/session/`, `rdp/server/`): live macOS RDP server verified end-to-end
      against **real Windows 11 `mstsc.exe`** over LAN (`2880×1800` HiDPI, TLS
      1.2/1.3, `[MS-RDPEGFX]` AVC420 hardware H.264, aspect-fit mouse mapping,
      `CAPSTYPE_LARGE_POINTER` HiDPI cursor, and keyboard/mouse control).
  - Removed the unneeded custom Windows client (`client/`) and custom JRDP
    host/protocol prototype so the repository focuses cleanly on the macOS RDP
    server for Windows `mstsc.exe`.
- **Missing:** Linux native UDP test run (decision 0050), live `[MS-RDPEUDP]` +
  `[MS-RDPEMT]` UDP multitransport tunnel wiring with `mstsc.exe`,
  `[MS-RDPECLIP]` clipboard sync, `[MS-RDPEDISP]` dynamic resize, `AVC444`
  sharp-text mode, and `[MS-RDPEA]` audio.

## Todo

### Phase 0: Standard-library UDP foundation

- [x] Specify and implement provisional IPv4 UDP in `System` (`specs/18-host.md`
      §18.10, `docs/decisions/0050-udp-networking.md`,
      `lib/System/network*.joyeer`, `compiler/codegen/linker.cpp`) and verify
      on Windows x64 and macOS ARM64 Debug/Release. Evidence:
      `language-designer` and `code-review` reviews completed; Windows x64 and
      macOS ARM64 passed `SystemTests` UDP suite, `E2EUdpO0`, `E2EUdpO2`, and
      `ModuleServiceTest.TheSystemLibraryChecksForEveryTargetPlatform`
      (2026-12-06).
- [ ] Run native loopback UDP tests (`SystemTests`, `E2EUdpO0`, `E2EUdpO2`) on
      Linux (x86-64 or AArch64) and record results in
      [decision 0050](../decisions/0050-udp-networking.md).
- [x] Profile per-datagram allocation overhead at 60 fps / 30 Mbps using
      `System.monotonicNanoseconds()`. Evidence:
      `benchmark/workloads/udp_remote_desktop.joyeer` (`-O2`, Windows x64)
      measured 1,221–1,273 Mbps with 0 packet loss (>40× headroom within a
      16.6 ms frame budget).

### Phase 1: Pure-Joyeer RDP wire stack, OpenSSL TLS & macOS HAL

- [x] Implement the macOS Objective-C media/input HAL (`example/remote-desktop/hal/`:
      `ScreenCaptureKit` aspect-fit capture, `VideoToolbox` low-latency H.264
      with cached-frame on-demand IDR & dynamic bitrate, `CGVirtualDisplay`,
      `CGEventPost` scaled mouse/keyboard/Unicode, HiDPI `NSCursor`, and
      `NSPasteboard`) with noncopyable `deinit` Joyeer wrappers. Evidence:
      compiled warning-free (`-Wall -Wextra`) and verified by
      `remote_desktop.rdp.e2e` Debug & Release.
- [x] Implement non-blocking TCP + OpenSSL 3 STARTTLS transport
      (`example/remote-desktop/rdp/tls/`) with in-memory self-signed RSA-2048
      X.509 v3 certificate (`serverAuth`, `keyUsage`, `basicConstraints`).
      Evidence: verified by `remote_desktop.rdp.e2e` and live Windows 11
      `mstsc.exe` TLS 1.2/1.3 sessions.
- [x] Implement pure-Joyeer `[MS-RDPBCGR]` + `[MS-RDPEDYC]` + `[MS-RDPEGFX]`
      AVC420 (ZGFX `PACKET_COMPR_TYPE_RDP8`) wire codec, XT scancode→macOS
      keymap, and `[MS-RDPEUDP]` wire codec + `RdpUdpEndpoint` over
      `System.udp*` (`example/remote-desktop/rdp/protocol/`). Evidence:
      `fern test --workspace example/remote-desktop/workspace.toml` passes
      `remote_desktop.rdp.wire.tests` in Debug and Release.

### Phase 2: Live Windows `mstsc.exe` -> macOS 60 fps MVP

- [x] Wire the `spawn` + bounded `channel` capture/encode pipeline into
      `remote-desktop-rdp-server` (`example/remote-desktop/rdp/session/`,
      `rdp/server/`) and verify end-to-end with Windows 11 `mstsc.exe` over LAN
      at 2880×1800 HiDPI (hardware H.264 AVC420 video, exact aspect-fit mouse
      alignment, `CAPSTYPE_LARGE_POINTER` HiDPI hardware cursor, and
      keyboard/mouse control). Evidence: automated `remote_desktop.rdp.e2e`
      (Debug & Release, 12/12 hardware-decoded frames) + live Windows 11
      `mstsc.exe` LAN verification (2026-12-07).

### Phase 3: Standard RDP over UDP (`[MS-RDPEUDP]` + `[MS-RDPEMT]`) over `System.udp*`

- [ ] Advertise `SC_MULTITRANSPORT` (`0x0C08`) in MCS Connect-Response and send
      `Server Initiate Multitransport Request PDU` (`UDPFECR` / `UDPFECL`) over
      TCP 3389 with a random 16-byte `securityCookie`.
- [ ] Implement the pure-Joyeer `[MS-RDPEUDP]` connection state machine over
      `System.udp*` (UDP port 3389 SYN/SYN-ACK/ACK, sequence numbers, RLE ACK
      vectors, retransmission, and RTT/congestion-driven bitrate control)
      paired with OpenSSL memory-BIO TLS/DTLS and `[MS-RDPEMT]` tunnel
      creation.
- [ ] Route `[MS-RDPEGFX]` AVC420/AVC444 video frames over the established UDP
      multitransport tunnel and verify live UDP streaming with Windows
      `mstsc.exe` (including graceful fallback to TCP 3389 when UDP is blocked).

### Phase 4: Desktop ergonomics, 4:4:4 crisp text & audio for `mstsc.exe`

- [ ] Implement bidirectional UTF-8 clipboard synchronization over
      `[MS-RDPECLIP]` (`cliprdr` static virtual channel) wiring `NSPasteboard`
      and `ClipboardSyncState`.
- [ ] Implement dynamic window-resize and HiDPI synchronization over
      `[MS-RDPEDISP]` (`Microsoft::Windows::RDS::DisplayControl` DVC) driving
      `CGVirtualDisplay` + `RDPGFX_RESET_GRAPHICS_PDU` so `mstsc.exe` fills the
      window without aspect-ratio letterboxing.
- [ ] Add crisp-text `AVC444` / `AVC444v2` (`RDPGFX_CODECID_AVC444`) support
      and `RDPGFX_QOE_FRAME_ACKNOWLEDGE_PDU` adaptive bitrate control for
      sharp IDE/UI text at 100% and 200% HiDPI.
- [ ] Add macOS system audio capture (`ScreenCaptureKit` audio) streamed to
      `mstsc.exe` over `[MS-RDPEA]` (`AUDIO_PLAYBACK_DVC`).

## Open questions

- **`UDPFECR` (TLS over reliable RDP-UDP) vs `UDPFECL` (DTLS over lossy RDP-UDP):**
  Windows `mstsc.exe` supports both; start with `UDPFECR` (reusing OpenSSL
  TLS 1.2 memory-BIO over pure-Joyeer `[MS-RDPEUDP]` sequencing/ACKs) or add
  `UDPFECL` (DTLS 1.2) for non-blocking lossy media once `UDPFECR` is verified
  against `mstsc.exe`.
- **Reusable UDP receive buffers:** Whether `System` should add
  `udpReceiveInto(socket:, buffer: inout [UInt8], ...)` or wait for
  non-escaping views ([decision 0039](../decisions/0039-non-escaping-views.md)).

## Out of scope

- Building or maintaining a custom Windows desktop client (Windows already
  ships `mstsc.exe`).
- Enterprise Active Directory CredSSP/Kerberos NLA, smart-card/printer/drive
  redirection, RD Gateway, browser/WebRTC clients, or Linux host capture.

## Progress log

- 2026-12-08: Simplified `example/remote-desktop/` to a macOS-only RDP server
  for Windows `mstsc.exe`: removed the custom Windows `client/`, custom JRDP
  UDP `host/` CLI, and custom JRDP `protocol/` prototype; moved the macOS HAL
  to `hal/`, added pure-Joyeer `[MS-RDPEUDP]` wire codec + `RdpUdpEndpoint`
  over `System.udp*` in `rdp/protocol/rdpeudp.joyeer` and portable unit tests
  in `tests/rdp_wire/`, and updated Plan 0019 around standard `[MS-RDPEUDP]` /
  `[MS-RDPEMT]` UDP transport + `[MS-RDPECLIP]` / `[MS-RDPEDISP]` / `AVC444` /
  `[MS-RDPEA]` for `mstsc.exe`.
- 2026-12-07: Verified live Windows 11 `mstsc.exe` -> macOS ARM64 RDP streaming
  over LAN (`2880x1800` HiDPI, TLS 1.2/1.3, `[MS-RDPEGFX]` AVC420 hardware
  VideoToolbox H.264, native hardware cursor, and mouse/keyboard control). Fixed
  ZGFX `PACKET_COMPR_TYPE_RDP8` (`0x04`) uncompressed framing, separate EGFX
  init packets, packed `START_FRAME` timestamps, X.509 v3 `serverAuth`
  extensions, cached-frame IDR on static desktops, 2 MiB frame buffer,
  `ScreenCaptureKit` aspect-fit `destinationRect` inverse mouse mapping, and
  `CAPSTYPE_LARGE_POINTER` HiDPI cursor scaling.
- 2026-12-06: Added v1 macOS RDP Server (`example/remote-desktop/rdp/`:
  OpenSSL 3 STARTTLS transport `remote_desktop.rdp.tls`, pure-Joyeer
  `[MS-RDPBCGR]` + `[MS-RDPEDYC]` + `[MS-RDPEGFX]` AVC420 wire stack
  `remote_desktop.rdp.wire`, session runner `remote_desktop.rdp.session`, and
  CLI binary `remote-desktop-rdp-server`) verified via `remote_desktop.rdp.e2e`.
- 2026-12-06: Implemented and verified provisional IPv4 UDP in `System`
  (decision 0050) on Windows x64 and macOS ARM64 Debug/Release and added the
  60 fps UDP loopback benchmark (`benchmark/workloads/udp_remote_desktop.joyeer`).
