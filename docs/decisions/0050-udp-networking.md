# 0050: Blocking IPv4 UDP networking in `System`

- Status: proposed (2026-12-06)
- Spec: [§18.10 UDP networking](../../specs/18-host.md#1810-udp-networking)
  (provisional)

## Context

`System` currently provides IPv4 TCP networking ([0012](0012-tcp-networking.md),
[0014](0014-network-timeouts.md), [0032](0032-tcp-read-queue.md)), but no
datagram transport. Latency-sensitive protocols (real-time streaming, remote
desktop, QUIC, custom discovery and telemetry) require IPv4 UDP with bounded
waits, readiness polling, and explicit buffer sizing, implemented in pure Joyeer
over the existing restricted C boundary ([§19](../../specs/19-c-interop.md)).

Constraints:

- No GC and deterministic destruction: a socket must be a noncopyable `deinit`
  owner with an explicit `consuming` close for error reporting, matching
  `TcpListener` and `TcpConnection`.
- Portable error classification: `NetworkError` is provisional (§18.6), and
  oversized datagrams occur on both receive truncation and OS send limits
  (`EMSGSIZE` 90 on Linux, `EMSGSIZE` 40 on macOS, `WSAEMSGSIZE` 10040 on
  Windows). Portable Joyeer code cannot match those OS numbers without a
  dedicated `NetworkError.MessageTooLong(Int)` variant.
- Zero C shims: Windows uses `ws2_32` (`@c_extern`), Linux uses raw kernel
  syscalls (`joyeer_intrinsic_syscall`, decision 0011), and macOS uses
  `libSystem`, matching `lib/System/network_*.joyeer`.
- Cross-platform consistency: Windows, Linux, and macOS diverge on three UDP
  edge cases that must be normalized in `System`:
  1. Oversized incoming datagrams: Winsock returns `WSAEMSGSIZE` (10040),
     whereas Linux and macOS silently truncate `recvfrom` unless detected.
  2. Unconnected ICMP port unreachable: Winsock enables `SIO_UDP_CONNRESET` by
     default, causing a later `recvfrom` on an unconnected socket to fail with
     `WSAECONNRESET`, unlike Linux and macOS.
  3. Spurious readiness on bad checksums: `poll` on Linux and macOS can report
     readability for a UDP packet that the kernel subsequently drops, causing a
     blocking `recvfrom` to stall past the caller's timeout.

## Options considered

1. **Datagram payloads as `String` (like TCP) vs `[UInt8]`.**
   - `String` matches `tcpSend`/`tcpReceive`, which were designed before
     `[UInt8]` matured. However, UDP datagrams are binary frames, and `String`
     forces a full copy (`contents.utf8()`) on every send.
   - `[UInt8]` crosses `@c_extern(..., pointer:)` with zero extra copy on
     Windows and macOS, avoids an extra `String.utf8()` conversion on Linux
     (where raw syscalls currently copy into a local mutable buffer for
     `joyeer_intrinsic_address_of`), and matches newer binary APIs
     (`Compression`, `Foundation.sha256`). Chosen: `[UInt8]`.
2. **Oversized incoming datagrams: silent truncation, a `truncated: Bool` field,
   or `NetworkError.MessageTooLong(Int)`.**
   - Silent truncation corrupts binary protocols silently.
   - A `truncated: Bool` field on `UdpDatagram` is easy for callers to forget to
     check and complicates Windows `WSAEMSGSIZE` length handling.
   - Reading into a `maximumBytes + 1` buffer (capped at 65,508 bytes) detects
     any datagram larger than `maximumBytes` uniformly on Windows, Linux, and
     macOS without `recvmsg`/`WSARecvMsg`. Adding `MessageTooLong(Int)` to the
     provisional `NetworkError` enum lets callers match both receive truncation
     and OS send-limit rejections (`EMSGSIZE`/`WSAEMSGSIZE`) portably without
     hardcoding platform error numbers. Chosen: `NetworkError.MessageTooLong`.
3. **Combined `udpSetBufferSizes` vs separate `inout` setters.**
   - A combined setter needs sentinel values when changing only one direction
     and has ambiguous partial failure if the second `setsockopt` fails.
   - Separate `udpSetReceiveBufferSize` and `udpSetSendBufferSize` taking
     `inout UdpSocket` and `sizeBytes: Int` avoid sentinels, make socket
     configuration mutation visible at the call site (§0.1), and report each
     failure unambiguously. Chosen: separate `inout` setters.
4. **Connected UDP (`udpConnect`), IPv6, multicast, broadcast, reusable receive
   buffers, and IOCP/kqueue UDP queues.**
   - Useful later, especially reusable buffers (`udpReceiveInto`) for
     zero-allocation high-packet-rate loops, but separable from the first
     provisional value-returning API and not foreclosed by it. Deferred.

## Decision

Add provisional IPv4 UDP networking to `System` as
[§18.10](../../specs/18-host.md#1810-udp-networking) and add
`MessageTooLong(Int)` to provisional `NetworkError` (§18.6):

- Types:
  - `UdpSocket`: opaque noncopyable `deinit` owner of an IPv4 datagram socket.
  - `UdpDatagram`: copyable `Equatable` struct with `bytes: [UInt8]`,
    `address: String`, and `port: Int`.
- Functions:
  - `udpBind(address: String, port: Int): Result<UdpSocket, NetworkError>`
  - `udpLocalPort(socket: UdpSocket): Result<Int, NetworkError>`
  - `udpSendTo(socket: UdpSocket, bytes: [UInt8], address: String, port: Int): Result<Void, NetworkError>`
  - `udpReceiveFrom(socket: UdpSocket, maximumBytes: Int, timeoutMillis: Int): Result<UdpDatagram, NetworkError>`
  - `udpPoll(sockets: [UdpSocket], timeoutMillis: Int): Result<[Int], NetworkError>`
  - `udpSetReceiveBufferSize(socket: inout UdpSocket, sizeBytes: Int): Result<Void, NetworkError>`
  - `udpSetSendBufferSize(socket: inout UdpSocket, sizeBytes: Int): Result<Void, NetworkError>`
  - `udpClose(socket: consuming UdpSocket): Result<Void, NetworkError>`
- Implementation:
  - Pure Joyeer in `lib/System/network.joyeer`, `network_windows.joyeer`,
    `network_linux.joyeer`, and `network_posix.joyeer`, sharing IPv4 parsing,
    timeout validation, polling, port inspection, and socket close with TCP.
  - `udpBind` creates a non-inheritable `SOCK_DGRAM` socket without
    `SO_REUSEADDR`. On Windows it disables `SIO_UDP_CONNRESET` via `WSAIoctl`.
  - Empty datagrams (`bytes.count == 0`) are valid and sent/received as 0-byte
    packets, using a 1-byte dummy buffer for the native pointer so no platform
    receives `NULL`.
  - `udpReceiveFrom` validates `maximumBytes` in `1...65507`, reads into a
    `maximumBytes + 1` buffer, and reports `.Err(.MessageTooLong(code))` if
    the datagram exceeds `maximumBytes`. On Linux and macOS, bounded waits use
    `MSG_DONTWAIT` with a single monotonic deadline loop (using a non-retrying
    poll wait so `EINTR` recomputes remaining time) to avoid spurious-readiness
    stalls.
  - On Windows, `compiler/codegen/linker.cpp` adds `"sendto"`, `"recvfrom"`,
    and `"setsockopt"` to the Winsock own-entry allowlist so UDP programs do
    not pull in CRT startup.

## Consequences

- Easier: Joyeer programs can implement low-latency UDP protocols, custom
  framing, and streaming directly in Joyeer across Windows, Linux, and macOS,
  with portable truncation and send-limit handling via `MessageTooLong`.
- Harder: existing exhaustive `match` expressions on provisional `NetworkError`
  gain one case (`MessageTooLong`). Each `udpReceiveFrom` allocates a bounded
  receive buffer (`maximumBytes + 1`), an owned payload array, and a peer
  address string, matching the existing value-returning `System` style; a
  future reusable-buffer receive can remove those per-packet allocations without
  breaking this API.
- Tests: loopback round-trips (empty 0-byte datagrams, binary bytes with
  NUL/invalid UTF-8, exact-boundary datagrams, and multi-kilobyte datagrams
  sized within macOS's 9,216-byte default `net.inet.udp.maxdgram`), peer
  address and port reply round-trip, invalid address/port/size/timeout
  validation, `AddressInUse` on duplicate bind, `TimedOut` for `0` and positive
  timeouts, `MessageTooLong` for both `maximumBytes + 1` and larger datagrams
  with the socket remaining usable afterward, Windows `SIO_UDP_CONNRESET`
  resilience on both `udpReceiveFrom` and `udpPoll`, `udpPoll` (idle, multi-socket
  ascending order, 64-socket bound), buffer size setters, `deinit` cleanup,
  non-inheritance across `runProcess`, and Windows CRT-free `ws2_32` linking.
- Diagnostics: none new at compile time.

## Evidence

- [0012](0012-tcp-networking.md) deferred UDP only until basic TCP and
  ownership landed; `deinit`, `[UInt8]`, and monotonic clocks are now
  implemented and validated across all three platforms.
- `lib/Compression` and `lib/Foundation/sha256.joyeer` establish `[UInt8]` as
  the standard binary buffer type in Joyeer libraries.
- **Windows x64 (2026-12-06):** Debug and Release passed `SystemTests` (full
  UDP loopback suite), `E2EUdpO0`, `E2EUdpO2`,
  `RuntimeSystemProgramHasNoCRuntime_udp`, and
  `ModuleServiceTest.TheSystemLibraryChecksForEveryTargetPlatform`.
- **macOS ARM64 (2026-12-06, Apple Silicon, Darwin 27.2.0, MacOSX26.5.sdk,
  LLVM/LLD 22.1.8):** Debug (`macos-debug`) and Release (`macos-release`)
  passed `E2EUdpO0`, `E2EUdpO2`,
  `ModuleServiceTest.TheSystemLibraryChecksForEveryTargetPlatform`, root
  `fern test` 7/7 (including `SystemTests` UDP suite), and
  `remote_desktop.transport.tests` 1/1.
- **Linux:** native execution validation pending.
