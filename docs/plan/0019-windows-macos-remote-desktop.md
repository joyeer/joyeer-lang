# 0019: Windows-to-macOS low-latency remote desktop in Joyeer

- Status: in progress (updated 2026-12-06)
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

Build a low-latency, 60 fps Windows-to-macOS remote desktop system that matches
Windows-to-Windows RDP desktop ergonomics (crisp text, zero-lag local mouse
cursor, dynamic window-driven resolution/HiDPI scaling, clipboard and key
mapping) while implementing as much of the system as possible in pure Joyeer
over the standard library's IPv4 UDP transport.

Only OS-mandated media, display, and input frameworks live behind thin,
handle-and-buffer C ABI shims modeled after `lib/UI/PlatformHAL/`. Capture-to-
encode on macOS and decode-to-present on Windows stay GPU-local (zero CPU pixel
copy), so Joyeer handles only compact compressed video packets and control
messages without GC pauses.

```text
macOS Host                                          Windows Client
+-----------------------------------------+         +-----------------------------------------+
| Thin ObjC++ HAL (C ABI: handles+[UInt8])|         | Thin Win32/D3D11 HAL (handles+[UInt8])  |
| - ScreenCaptureKit + CGVirtualDisplay   |         | - Media Foundation / D3D11VA -> SwapChain|
| - VideoToolbox (H.264/HEVC low-latency) |         | - Local HW cursor + Raw Input + Clipboard|
| - CGEventPost + NSCursor shape polling  |         +-----------------------------------------+
+-----------------------------------------+                             ^
                     ^                                                  | C ABI
                     | C ABI                                            v
                     v                              +-----------------------------------------+
+-----------------------------------------+         | Joyeer Client Core                      |
| Joyeer Host Core                        |         | - Packet reassembly + NACK / IDR request|
| - 1200B MTU fragmentation + pacing      |  UDP    | - Reliable ordered control channel      |
| - Reliable ordered control channel      |<------->| - Key/clipboard/cursor/resize state     |
| - RTT/loss adaptive bitrate control     | System  | - spawn + bounded channel pipeline      |
| - spawn + bounded channel pipeline      | .udp*   +-----------------------------------------+
+-----------------------------------------+
```

## Architecture summary

### Pure-Joyeer core (shared across host and client)

- **UDP transport layer over `System.udp*`:**
  - Compact 16–24 byte binary packet header (`magic`, `type`, `sessionId`,
    `frameId`, `sliceIndex`, `sliceCount`, `timestampNs`) with a 1,200-byte MTU
    ceiling to avoid IP fragmentation.
  - **Dual-channel semantics over one UDP socket:**
    - *Unreliable low-latency media channel* for video/audio frames: recover
      isolated packet loss via 1-RTT NACK (or optional XOR FEC); on reference
      frame loss or budget expiry, send `REQUEST_IDR` to recover immediately
      without head-of-line blocking.
    - *Lightweight reliable ordered control channel* (sequence numbers, ACKs,
      bounded retransmission in pure Joyeer) for input events, cursor shapes,
      display resize requests, and clipboard sync.
  - **Timing and rate control:** measure RTT, inter-arrival jitter, and loss
    ratio with `System.monotonicNanoseconds()` to adjust encoder target bitrate
    dynamically.
  - **Security:** start over LAN or Tailscale/WireGuard tunnels; add optional
    pure-Joyeer X25519 + ChaCha20-Poly1305 encryption later for direct WAN use.
- **Concurrency and ownership:**
  - Separate `spawn` tasks linked by bounded `channel`s (capture/encode -> UDP
    send; UDP receive/reassemble -> decode/present; dedicated input/control
    path).
  - Noncopyable `deinit` structs own sockets, sessions, encoder/decoder
    instances, virtual displays, and windows so teardown is deterministic.
- **RDP-parity desktop ergonomics:**
  1. *Local cursor separation:* hide the cursor in `ScreenCaptureKit`, sync
     cursor bitmaps and hotspots over the control channel on change, and render
     a native hardware cursor on Windows.
  2. *Dynamic resolution and HiDPI:* forward Windows client resize/DPI events
     and reconfigure a macOS `CGVirtualDisplay` to match without letterboxing.
  3. *Sharp text:* start with low-latency H.264/HEVC 4:2:0, then add HEVC 4:4:4
     (or dual-stream AVC444) so colored IDE/UI text stays crisp.
  4. *Input and clipboard:* map Windows `Ctrl`/`Win`/`Alt` to macOS
     `Cmd`/`Ctrl`/`Opt` and synchronize UTF-8 clipboards.

### Thin native HAL boundaries (§19 C ABI)

- **macOS Host HAL (ObjC++):** `ScreenCaptureKit` (`IOSurface` zero-copy into
  `VideoToolbox` low-latency H.264/HEVC with B-frames disabled, dynamic bitrate,
  and on-demand IDR), `CGVirtualDisplay` for headless/dynamic sizing,
  `CGEventPost` for input injection, and `NSCursor` polling for cursor shapes.
- **Windows Client HAL (C++):** `Media Foundation` / `D3D11VA` hardware decode
  directly into a `D3D11` swap-chain texture (no CPU readback), Win32 window +
  Raw Input mouse/keyboard capture, `CreateIconIndirect`/`SetCursor` hardware
  cursor updates, and Win32 clipboard notifications.

## Definition of done

- `System` IPv4 UDP (§18.10) passes native loopback and link tests on Windows,
  Linux, and macOS.
- A pure-Joyeer protocol and framing library passes unit tests covering header
  codec, 1,200-byte MTU fragmentation/reassembly, out-of-order and dropped
  slices, `REQUEST_IDR` triggering, and reliable control-channel delivery under
  simulated packet loss and reordering.
- A synthetic 60 fps UDP benchmark under `benchmark/` sustains 10–30 Mbps
  loopback streaming with bounded latency and zero allocation leaks.
- The Windows client connects to the macOS host over LAN/Tailscale at 60 fps
  with hardware encode/decode, responsive mouse/keyboard control, local
  hardware cursor rendering, dynamic window-resize resolution matching, and
  bidirectional UTF-8 clipboard sync.
- All host/client native handles close deterministically via `deinit` with zero
  reported runtime allocation leaks on clean disconnect.

## Current state

- **Implemented and verified on Windows x64 and macOS ARM64:**
  - Provisional IPv4 UDP in `System`
    (`UdpSocket`, `UdpDatagram`, `udpBind`, `udpLocalPort`, `udpSendTo`,
    `udpReceiveFrom`, `udpPoll`, `udpSetReceiveBufferSize`,
    `udpSetSendBufferSize`, `udpClose`, and `NetworkError.MessageTooLong`),
    documented in [§18.10](../../specs/18-host.md#1810-udp-networking) and
    [decision 0050](../decisions/0050-udp-networking.md). Native Debug/Release
    tests pass on Windows x64 and macOS ARM64 (`SystemTests`, `E2EUdpO0`,
    `E2EUdpO2`, `ModuleServiceTest.TheSystemLibraryChecksForEveryTargetPlatform`).
  - Pure-Joyeer transport & ergonomics library `remote_desktop.transport` under
    `example/remote-desktop/protocol/` (`JRDP` v1 binary codec including
    `VideoNack`, 1,200-byte MTU video fragmentation/reassembly, 1-RTT NACK
    retransmit cache, `REQUEST_IDR` and keyframe gating, RTT/jitter/loss AIMD
    bitrate controller, reliable ordered SACK control channel, configurable
    Windows-to-macOS VK/modifier key mapping, echo-suppressed bidirectional
    clipboard sync, even-dimension display resize debouncer, session/RTT
    tracker, and `UdpEndpoint`), verified by `remote_desktop.transport.tests`
    in Debug and Release.
  - **macOS Host HAL + Host executable (`example/remote-desktop/host/`):**
    thin Objective-C HAL (`rd_host_native.h`, `rd_host_macos.m`,
    `rd_decoder_macos.m`) compiled with `-fmodules -fno-objc-arc` covering
    `ScreenCaptureKit` zero-copy capture, `VideoToolbox` low-latency H.264 and
    HEVC Annex-B encoding with forced IDR and live bitrate control, runtime
    `CGVirtualDisplay` HiDPI reconfiguration, `CGEventPost` input injection,
    `NSCursor` shape polling, and `NSPasteboard` UTF-8 clipboard sync, paired
    with noncopyable `deinit` Joyeer wrappers (`remote_desktop.host.hal`) and
    the `spawn` + bounded `channel` host binary (`remote-desktop-host`).
    Verified end-to-end on macOS ARM64 (`remote_desktop.macos.e2e` Debug and
    Release: real Apple Silicon hardware H.264 & HEVC encode/decode, dynamic
    1280×720→1600×900 resize, 1-RTT NACK recovery, hardware IDR recovery, and
    reliable control channel over real loopback UDP).
  - **Windows Client HAL + Client executable (`example/remote-desktop/client/`):**
    thin C++20 Win32/D3D11/Media Foundation HAL (`rd_client_native.h`,
    `rd_client_win32.cpp`) implementing Win32 + Raw Input capture, Per-Monitor
    v2 DPI resize events, D3D11VA/Media Foundation zero-copy decode to DXGI
    swap chain, `CreateIconIndirect` native hardware cursor rendering, and
    Win32 UTF-8 clipboard sync, paired with noncopyable `deinit` Joyeer
    wrappers (`remote_desktop.client.hal`) and the deadlock-free `spawn` +
    bounded `channel` client binary (`remote-desktop-client`). The Joyeer
    client modules pass full compiler frontend/IR lowering and LLVM IR
    emission; native Windows C++ compilation and two-machine live Windows↔macOS
    LAN/Tailscale testing remain pending on a Windows host.
  - Synthetic 60 fps UDP loopback benchmark
    (`benchmark/workloads/udp_remote_desktop.joyeer`), sustaining 1,221–1,273
    Mbps (~7.5 µs/packet, 0.4 ms per 62.5 KiB frame) on Windows x64 `-O2` with
    zero packet loss.
- **Missing:** native Linux UDP execution validation, native Windows C++ HAL
  build + live two-machine Windows-to-macOS LAN/Tailscale streaming acceptance,
  and remaining Phase 4 items (4:4:4 mode, Opus audio, optional X25519 +
  ChaCha20-Poly1305 encryption).

## Todo

### Phase 0: Standard-library UDP foundation

- [x] Specify and implement provisional IPv4 UDP in `System` (`specs/18-host.md`
      §18.10, `docs/decisions/0050-udp-networking.md`,
      `lib/System/network*.joyeer`, `compiler/codegen/linker.cpp`) and verify
      on Windows x64 Debug and Release. Evidence: `language-designer` and
      `code-review` reviews completed; Windows x64 `scripts/validate.py
      --no-retry` passed `fern test` 7/7 (including `SystemTests` UDP suite)
      and CTest `E2EUdpO0`, `E2EUdpO2`,
      `RuntimeSystemProgramHasNoCRuntime_udp`, and
      `ModuleServiceTest.TheSystemLibraryChecksForEveryTargetPlatform` in Debug
      and Release (2026-12-06; 9 pre-existing unrelated `main` CTest failures
      recorded).
- [ ] Run native loopback UDP tests (`SystemTests`, `E2EUdpO0`, `E2EUdpO2`) on
      macOS ARM64 and Linux (x86-64 or AArch64) and record results in
      [decision 0050](../decisions/0050-udp-networking.md). *(macOS ARM64
      Debug & Release verified 2026-12-06 and recorded in decision 0050; Linux
      pending.)*
- [x] Profile per-datagram allocation overhead at 60 fps / 30 Mbps; if receive
      allocations become a bottleneck, design and add a reusable-buffer receive
      API (e.g., `udpReceiveInto`) via a decision record and spec update.
      Evidence: `benchmark/workloads/udp_remote_desktop.joyeer` (`-O2`, Windows
      x64) measured 1,221 Mbps at 10 Mbps/60 fps frame size (138 µs/frame,
      7,682 ns/packet) and 1,273 Mbps at 30 Mbps/60 fps frame size (398
      µs/frame, 7,510 ns/packet) with 0 packet loss; >40× headroom within a
      16.6 ms frame budget, so `udpReceiveInto` is not needed yet.

### Phase 1: Pure-Joyeer streaming & control protocol prototype

- [x] Define the project/module layout for the shared Joyeer protocol library,
      macOS host, and Windows client. Evidence: `example/remote-desktop/`
      workspace (`workspace.toml`, `README.md`, `protocol/project.toml`,
      `tests/protocol/project.toml`).
- [x] Implement pure-Joyeer binary packet encoding/decoding, 1,200-byte MTU
      frame fragmentation/reassembly, session handshake/heartbeat, and
      `REQUEST_IDR` recovery on missing video slices. Evidence:
      `example/remote-desktop/protocol/wire.joyeer`, `reassembler.joyeer`,
      `session.joyeer`; verified by `remote_desktop.transport.tests` (Debug &
      Release) and `code-review` regression fixes.
- [x] Implement the pure-Joyeer reliable ordered control channel (sequence
      numbers, ACKs, bounded retransmission) for input, cursor, resize, and
      clipboard messages. Evidence:
      `example/remote-desktop/protocol/control.joyeer` (32-bit SACK, exponential
      backoff, multi-chunk framing, invalid/oversized resynchronization);
      verified by `remote_desktop.transport.tests` (Debug & Release).
- [x] Add deterministic unit tests (in-memory loss/reordering simulator +
      loopback UDP) covering reassembly, IDR recovery, and reliable control
      delivery. Evidence: `example/remote-desktop/tests/protocol/main.joyeer`,
      passing `fern test --workspace example/remote-desktop/workspace.toml` in
      both Debug and Release on Windows x64.
- [x] Add a synthetic 60 fps / 10–30 Mbps loopback throughput and latency
      benchmark under `benchmark/` using `System.monotonicNanoseconds()`.
      Evidence: `benchmark/workloads/udp_remote_desktop.joyeer` compiled at
      `-O2` and run on Windows x64 (300/300 frames, 0 drops, 1,221–1,273 Mbps).

### Phase 2: Minimal native HAL shims & end-to-end 60 fps MVP

- [x] Define the macOS Host media/input C ABI contract and implement the thin
      ObjC HAL (`ScreenCaptureKit` capture -> `VideoToolbox` low-latency
      H.264/HEVC encoder with on-demand IDR and dynamic bitrate + `CGEventPost`
      input injection). Evidence: `example/remote-desktop/host/hal/native/rd_host_native.h`,
      `rd_host_macos.m`, `rd_decoder_macos.m`, `host/hal/host_hal.joyeer`, and
      `example/remote-desktop/CMakeLists.txt`; compiled warning-free (`-Wall -Wextra`)
      and verified end-to-end on macOS ARM64 Debug and Release via
      `remote_desktop.macos.e2e` (real VideoToolbox H.264 & HEVC encode/decode,
      forced hardware IDR, dynamic bitrate, and loopback UDP streaming).
- [ ] Define the Windows Client decode/display/input C ABI contract and implement
      the thin C++ HAL (`Media Foundation` / `D3D11VA` hardware decode directly
      to `IDXGISwapChain` + Win32 window and Raw Input mouse/keyboard capture).
      *(Contract `rd_client_native.h`, C++20 HAL `rd_client_win32.cpp`, and
      Joyeer wrapper `client/hal/client_hal.joyeer` implemented and Joyeer IR
      emission verified 2026-12-06; native Windows MSVC build and runtime test
      pending on Windows.)*
- [ ] Wire host and client `spawn` + `channel` pipelines in Joyeer and verify
      live 60 fps Windows-to-macOS desktop streaming with mouse and keyboard
      control over LAN/Tailscale. *(Both `host/main.joyeer` and
      `client/main.joyeer` pipelines implemented; `remote-desktop-host` builds
      and `remote_desktop.macos.e2e` passes macOS loopback streaming; live
      two-machine Windows-to-macOS LAN/Tailscale run pending.)*

### Phase 3: Windows-RDP-grade desktop ergonomics

- [ ] Implement local hardware cursor separation (hide cursor in
      `ScreenCaptureKit`, poll `NSCursor` bitmap/hotspot changes, transmit via
      reliable control channel, render native Win32 hardware cursor). *(macOS
      `showsCursor = NO` + `NSCursor` polling, Windows `CreateIconIndirect` /
      `WM_SETCURSOR` HAL, and control-channel wiring implemented; live
      two-machine verification pending.)*
- [ ] Implement dynamic resolution and HiDPI synchronization using macOS
      `CGVirtualDisplay` driven by Windows client window resize and DPI events.
      *(`ResizeController`, runtime `CGVirtualDisplay` + `SCStreamConfiguration`
      + `VideoToolbox` reconfigure, and Win32 `WM_SIZE`/`WM_DPICHANGED` hooks
      implemented; 1280×720→1600×900 live encoder/decoder resize verified in
      `remote_desktop.macos.e2e`; live Windows HiDPI end-to-end verification
      pending.)*
- [ ] Implement configurable Windows-to-macOS modifier key mapping
      (`Ctrl`/`Win`/`Alt` <-> `Cmd`/`Ctrl`/`Opt`) and bidirectional UTF-8
      clipboard synchronization. *(`KeyMapMode` / `mapWindowsKeyToMac`,
      `ClipboardSyncState`, `NSPasteboard` host HAL, and Win32 `CF_UNICODETEXT`
      client HAL implemented and unit-tested in `remote_desktop.transport.tests`
      and `remote_desktop.macos.e2e`; live two-machine verification pending.)*

### Phase 4: Weak-network resilience, 4:4:4 text quality, audio & security

- [x] Add 1-RTT NACK retransmission (and optional lightweight XOR FEC) plus
      RTT/jitter/loss-driven adaptive bitrate control using
      `System.monotonicNanoseconds()`. Evidence: `VideoNack` wire codec
      (`protocol/wire.joyeer`), `VideoReassembler.pollNacks`
      (`protocol/reassembler.joyeer`), `SliceRetransmitCache`
      (`protocol/nack.joyeer`), and `BitrateController` (`protocol/bitrate.joyeer`)
      wired into `host/main.joyeer` and `client/main.joyeer`; verified by
      `remote_desktop.transport.tests` and `remote_desktop.macos.e2e` (real
      loopback 1-RTT NACK recovery with 0 IDRs triggered). *(Optional XOR FEC
      deferred unless WAN loss profiling requires it.)*
- [ ] Add crisp-text 4:4:4 encoding/decoding mode (Apple Silicon HEVC 4:4:4 or
      dual-stream AVC444) and verify IDE/text readability at 100% and HiDPI
      scales.
- [ ] Add system audio capture (`ScreenCaptureKit`) and low-latency audio
      streaming (Opus) synchronized with the video timeline.
- [ ] Evaluate and add optional pure-Joyeer end-to-end transport encryption
      (X25519 key exchange + ChaCha20-Poly1305 AEAD) for direct WAN
      connections without Tailscale/VPN.

## Open questions

- **Reusable UDP receive buffers:** Whether `System` should add
  `udpReceiveInto(socket:, buffer: inout [UInt8], ...)` or wait for
  non-escaping views ([decision 0039](../decisions/0039-non-escaping-views.md));
  to be settled by a follow-up decision record after Phase 1 benchmarking.
- **4:4:4 video path:** Whether Windows `D3D11VA` hardware decoders on target
  GPUs broadly support HEVC 4:4:4 or whether dual-stream 4:2:0 (RDP AVC444
  style) is needed as the universal fallback; to be recorded before Phase 4.

## Out of scope

- Replacing macOS's built-in VNC server or full enterprise RDP features
  (Active Directory CredSSP/Kerberos NLA, smart-card/printer/drive redirection,
  RD Gateway). *(Note: v1 adds a macOS `[MS-RDPBCGR]` + TLS + `[MS-RDPEGFX]`
  AVC420 RDP server `remote-desktop-rdp-server` so Windows `mstsc.exe` can
  connect directly to macOS without installing a custom Windows client first.)*
- Browser/WebRTC clients, TURN/STUN public relay infrastructure, or multi-user
  remote session management.
- Linux host capture or mobile clients in the initial milestone.

## Progress log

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
  CLI binary `remote-desktop-rdp-server`) so Windows built-in Remote Desktop
  Connection (`mstsc.exe`) can connect directly to macOS over TCP 3389 with
  hardware VideoToolbox H.264 streaming, native Fast-Path cursor updates, and
  XT scancode / scaled mouse `CGEventPost` input. Verified end-to-end on macOS
  ARM64 Debug & Release via `remote_desktop.rdp.e2e`.
- 2026-12-06: Verified macOS ARM64 native UDP (`E2EUdpO0`, `E2EUdpO2`,
  `SystemTests`, `remote_desktop.transport.tests`) in Debug & Release and
  recorded evidence in decision 0050. Implemented Phase 2–3 macOS Host HAL
  (`ScreenCaptureKit`, `VideoToolbox` H.264/HEVC, `CGVirtualDisplay`,
  `CGEventPost`, `NSCursor`, `NSPasteboard`) + `remote-desktop-host` binary,
  Windows Client C++20 HAL (Win32/Raw Input/D3D11/Media Foundation/HW cursor/
  clipboard) + `remote-desktop-client` Joyeer pipeline, Phase 3 pure-Joyeer
  ergonomics (key mapping, echo-suppressed clipboard, resize debouncer), and
  Phase 4.1 1-RTT NACK + AIMD adaptive bitrate control. Verified end-to-end on
  macOS ARM64 with `remote_desktop.macos.e2e` (Debug & Release).
- 2026-12-06: Moved the remote desktop workspace from `tools/remote-desktop/`
  to `example/remote-desktop/` and indexed it in `example/README.md`.
- 2026-12-06: Completed Phase 1 (`example/remote-desktop/` workspace, pure-Joyeer
  `remote_desktop.transport` codec/reassembler/SACK control channel/session,
  Debug & Release `fern test`, `code-review` fixes, and 60 fps UDP benchmark
  sustaining 1,221–1,273 Mbps on Windows x64 `-O2`); checked off Phase 0
  profiling and all Phase 1 items.
- 2026-12-06: Created plan 0019 from the Windows-to-macOS Joyeer remote desktop
  architecture discussion and checked off Phase 0 Windows x64 IPv4 UDP
  implementation and validation.
