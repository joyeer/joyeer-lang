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

- **Implemented and verified on Windows x64:**
  - Provisional IPv4 UDP in `System`
    (`UdpSocket`, `UdpDatagram`, `udpBind`, `udpLocalPort`, `udpSendTo`,
    `udpReceiveFrom`, `udpPoll`, `udpSetReceiveBufferSize`,
    `udpSetSendBufferSize`, `udpClose`, and `NetworkError.MessageTooLong`),
    documented in [§18.10](../../specs/18-host.md#1810-udp-networking) and
    [decision 0050](../decisions/0050-udp-networking.md). Native Windows x64
    Debug/Release tests pass (`SystemTests`, `E2EUdpO0`, `E2EUdpO2`,
    `RuntimeSystemProgramHasNoCRuntime_udp`), and frontend compilation checks
    pass for Windows, Linux, and macOS targets.
  - Pure-Joyeer transport library `remote_desktop.transport` under
    `example/remote-desktop/` (`JRDP` v1 binary codec, 1,200-byte MTU video
    fragmentation and out-of-order reassembly with `REQUEST_IDR` and keyframe
    gating, reliable ordered control channel with 32-bit SACK and automatic
    multi-chunk framing, session handshake/heartbeat/RTT tracker, and
    `UdpEndpoint`), verified by `remote_desktop.transport.tests` in Debug and
    Release.
  - Synthetic 60 fps UDP loopback benchmark
    (`benchmark/workloads/udp_remote_desktop.joyeer`), sustaining 1,221–1,273
    Mbps (~7.5 µs/packet, 0.4 ms per 62.5 KiB frame) on Windows x64 `-O2` with
    zero packet loss — confirming per-datagram allocation overhead is not a
    bottleneck at 10–30 Mbps.
- **Already available in Joyeer:** `spawn`, `JoinHandle<R>`, bounded `channel`,
  `System.monotonicNanoseconds()`, noncopyable `deinit` types, `@platform`
  selection, and the `lib/UI/PlatformHAL/` C ABI pattern.
- **Missing:** native Linux and macOS UDP execution validation, and the
  macOS/Windows media, display, and input HAL shims (Phases 2–4).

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
      [decision 0050](../decisions/0050-udp-networking.md).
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

- [ ] Define the macOS Host media/input C ABI contract and implement the thin
      ObjC++ HAL (`ScreenCaptureKit` capture -> `VideoToolbox` low-latency
      H.264/HEVC encoder with on-demand IDR and dynamic bitrate + `CGEventPost`
      input injection).
- [ ] Define the Windows Client decode/display/input C ABI contract and implement
      the thin C++ HAL (`Media Foundation` / `D3D11VA` hardware decode directly
      to `IDXGISwapChain` + Win32 window and Raw Input mouse/keyboard capture).
- [ ] Wire host and client `spawn` + `channel` pipelines in Joyeer and verify
      live 60 fps Windows-to-macOS desktop streaming with mouse and keyboard
      control over LAN/Tailscale.

### Phase 3: Windows-RDP-grade desktop ergonomics

- [ ] Implement local hardware cursor separation (hide cursor in
      `ScreenCaptureKit`, poll `NSCursor` bitmap/hotspot changes, transmit via
      reliable control channel, render native Win32 hardware cursor).
- [ ] Implement dynamic resolution and HiDPI synchronization using macOS
      `CGVirtualDisplay` driven by Windows client window resize and DPI events.
- [ ] Implement configurable Windows-to-macOS modifier key mapping
      (`Ctrl`/`Win`/`Alt` <-> `Cmd`/`Ctrl`/`Opt`) and bidirectional UTF-8
      clipboard synchronization.

### Phase 4: Weak-network resilience, 4:4:4 text quality, audio & security

- [ ] Add 1-RTT NACK retransmission (and optional lightweight XOR FEC) plus
      RTT/jitter/loss-driven adaptive bitrate control using
      `System.monotonicNanoseconds()`.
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

- Replacing macOS's built-in VNC server or implementing a full Microsoft RDP
  server (`[MS-RDPBCGR]` / `mstsc` compatibility).
- Browser/WebRTC clients, TURN/STUN public relay infrastructure, or multi-user
  remote session management.
- Linux host capture or mobile clients in the initial milestone.

## Progress log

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
