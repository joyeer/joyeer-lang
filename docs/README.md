# Joyeer Documentation Index

The normative language definition is the [specification](../specs/README.md), with design
explanations alongside the rules in each chapter. Implementation notes
describe the current compiler, and plan documents track incomplete work.
Explanations and plans do not add language rules or implementation guarantees.

## Start here

| Goal | Document |
|---|---|
| Learn the language | [Language specification](../specs/README.md) |
| Use Joyeer with an AI coding agent | [Portable Joyeer skill](../skills/README.md) |
| Understand the design and cost goals | [specs/00-preamble.md](../specs/00-preamble.md) |
| Understand memory and ownership | [specs/04-memory.md](../specs/04-memory.md) |
| Understand parameter access | [Access effects](../specs/04-memory.md#42-access-effects-on-parameters) |
| Understand contracts and verification limits | [specs/09-contracts.md](../specs/09-contracts.md) |
| Read the C binding design and distinguish its implemented subset | [specs/19-c-interop.md](../specs/19-c-interop.md) and [impl/c-interop.md](impl/c-interop.md) |
| See what the compiler implements | [impl/supported-features.md](impl/supported-features.md) |
| Follow a compilation through the source code | [Reading the Joyeer compiler](../compiler/README.md) |
| Use the first local project-manager version | [impl/fern.md](impl/fern.md) |
| Use the optional miniz-backed ZIP library | [Compression](impl/compression.md) |
| Disassemble Java classes and JARs with an AI agent | [moss](../tools/moss/README.md) and its [skill](../tools/moss/skills/moss/SKILL.md) |
| Understand the runtime and public library | [Runtime implementation](impl/runtime.md) and [Standard modules](../specs/12-modules.md#125-standard-modules) |
| See how the compiler finds the standard library | [Compiler CLI](impl/backend.md#2-cli) |
| See a larger program (a Markdown web server over the provisional [TCP API](../specs/18-host.md#186-tcp-networking)) | [example/](../example/README.md) |
| Build from source | [building.md](building.md) |
| Install a local Debug compiler | [Debug installation](building.md#local-debug-installation) |
| Contribute | [AGENTS.md](../AGENTS.md) |

## Specification

The files under [specs/](../specs/) contain the normative chapters:
lexical structure, types, declarations, memory, expressions, statements,
patterns, errors, contracts, modules, naming, portable host operations, and
restricted C interoperation. Reserved keywords and syntax, worked examples,
and the consolidated grammar follow the numbered chapters as appendices.
[specs/README.md](../specs/README.md) indexes the chapters and appendices.

Design rationale, design notes, and cost notes explain the adjacent rules.
They are not separate specifications; future proposals remain explicitly
distinguished from adopted rules and current implementation support.

## Implementation

The compiler lowers typed Joyeer IR through LLVM to native executables.

| Document | Topic |
|---|---|
| [supported-features.md](impl/supported-features.md) | Current executable language surface, pipeline, and limits |
| [lexer.md](impl/lexer.md) | Token model, spans, recovery, and supported lexical surface |
| [parser.md](impl/parser.md) | Parser grammar, syntax AST, and recovery contract |
| [name-resolution.md](impl/name-resolution.md) | Scopes, symbols, references, and diagnostics |
| [type-checking.md](impl/type-checking.md) | Canonical compile-time types and typed overlays |
| [methods.md](impl/methods.md) | Methods, extensions, `self` and `Self`: receiver model, per-stage behavior, and limits |
| [semantic-analysis.md](impl/semantic-analysis.md) | Return, reachability, initialization, and warning analysis |
| [diagnostics.md](impl/diagnostics.md) | Stable IDs, source rendering, fix-its, and notes |
| [ir.md](impl/ir.md) | Typed backend-neutral IR, verifier, ownership, and lowering |
| [backend.md](impl/backend.md) | LLVM emission, backend ABI, platform linking, debug artifacts, and performance measurement |
| [c-interop.md](impl/c-interop.md) | Authorized scalar and buffer C bindings, object generation, explicit native-library inputs, and acceptance gates |
| [compression.md](impl/compression.md) | Optional miniz-backed ZIP module, limits, ownership, build and packaging |
| [runtime.md](impl/runtime.md) | Process entry, the Joyeer runtime (`lib/Runtime/`), ownership, collections, and where the host operations live |
| [fern.md](impl/fern.md) | Joyeer-written module/workspace workflow, manifest rules, and bootstrap/self-build |
| [string.md](impl/string.md) | String representation and operations |
| [ui.md](impl/ui.md) | Proposed desktop UI framework specification: Platform HAL C ABI, GPU primitives, Glyph Atlas, Flexbox, and TEA/`Style` contract |

## Plans

[plan/](plan/README.md) tracks incomplete multi-step work. Every plan follows
the [plan rules](plan/README.md#rules): a `Todo` checklist updated in every
iteration, a progress log, and deletion once every item is done. Start from the
[template](plan/template.md).

| Plan | Topic |
|---|---|
| [0001](plan/0001-package-manager.md) | Package manager: native and release gates, cache publication and cleanup, remote packages |
| [0014](plan/0014-systems-language-readiness.md) | Language review follow-up: views, explicit copies, hashing, closures, the `unsafe` tier, backend optimizations, AI tooling |
| [0016](plan/0016-swift-style-benchmarks.md) | Swift-style benchmark runner and reporting: in-process Joyeer timing over `stdout` + unified Python driver and Markdown reports |
| [0017](plan/0017-desktop-ui-framework.md) | Desktop UI framework: GPUI-style GPU rendering, native text to Glyph Atlas, pure-Joyeer Flexbox, TEA pure-function components, and staged language/toolchain changes |
| [0018](plan/0018-ios-ipados-ui-apps.md) | iOS and iPadOS UI applications: ARM64 cross-compilation, shared Metal/CoreText HAL, host-driven `AppDriver`, UIKit shell, and mobile controls |
| [0019](plan/0019-windows-macos-remote-desktop.md) | macOS RDP server for Windows `mstsc.exe` in Joyeer: pure-Joyeer `[MS-RDPBCGR]` / `[MS-RDPEGFX]` / `[MS-RDPEUDP]` over `System.udp*` + thin macOS `ScreenCaptureKit`/`VideoToolbox` HAL |

## Decisions

[decisions/](decisions/README.md) records contested or non-obvious choices and
why the alternatives were rejected. They are not normative; the adopted rule is
in the spec.

| Record | Decision |
|---|---|
| [0001](decisions/0001-stdin-line-reading.md) | Line-oriented standard input with a required byte limit |
| [0002](decisions/0002-platform-annotation.md) | `@platform` selects per-OS function variants |
| [0003](decisions/0003-pure-joyeer-filesystem.md) | The filesystem in Joyeer, with bare byte pointers |
| [0004](decisions/0004-remove-host-builtins.md) | Remove the compiler's host built-ins; `System` is the only provider |
| [0005](decisions/0005-runtime-unsafe-memory.md) | A runtime-only unsafe memory layer of `Int`-address intrinsics |
| [0006](decisions/0006-runprocess-in-joyeer.md) | `runProcess` in Joyeer over `CreateProcessW` and `posix_spawn` |
| [0007](decisions/0007-stdio-in-joyeer.md) | `writeStderr` and `readStdinLine` over the C library's own streams |
| [0008](decisions/0008-runtime-core-build-shape.md) | The Joyeer runtime core is one module compiled by the build-tree compiler into one object in `JoyeerRuntime` |
| [0009](decisions/0009-runtime-core-capabilities.md) | What the Joyeer runtime core needs from the compiler: static storage, indirect calls, core units, the entry point, data symbols, panic messages |
| [0010](decisions/0010-floating-point-printing.md) | `Float` and `Double` printing in Joyeer: exact `%.17g` / `%.9g` bytes, big-integer digit generation, `nan` |
| [0011](decisions/0011-runtime-without-the-c-library.md) | The runtime without the C library (Tier 2): size-class allocator over the system, owned output and exit, own entry |
| [0012](decisions/0012-tcp-networking.md) | Provisional IPv4 TCP in `System`: opaque listener and connection owners, bounded receive, and platform backends |
| [0013](decisions/0013-concurrency-model.md) | Concurrency (accepted direction): share-nothing threads, ownership moved through tasks and bounded channels, no shared mutable state; timeouts and readiness polling first |
| [0014](decisions/0014-network-timeouts.md) | TCP receive and accept timeouts, bounded send and connect, and an HTTP request-head deadline |
| [0015](decisions/0015-noncopyable-and-linear-types.md) | Noncopyable and linear types and handles that close (accepted, implemented): copy and consume checks, a "must be consumed" analysis, consuming a pattern binding; the open fork is `deinit` versus a restricted resource annotation |
| [0016](decisions/0016-thread-primitives.md) | Thread, mutex and condition primitives in the runtime (accepted, implemented): runtime-owned trampoline, caller-supplied storage, 8 MiB stacks, at most 256 unjoined threads |
| [0017](decisions/0017-runtime-thread-safety.md) | Runtime thread safety (accepted, implemented): locks taken only while a second thread exists, OS-assisted sleeping locks, atomic `print`, first-panic-wins |
| [0018](decisions/0018-tasks.md) | Tasks (accepted design, in implementation): `spawn`, `JoinHandle<R>` and `consume h.join()`, one heap block per task, `Array.consumeEmpty()` |
| [0019](decisions/0019-channels.md) | Channels (accepted, implemented): single-sender, single-receiver bounded channels, `send` returns `Result<Void, ChannelClosed>`, a runtime object with a lock-protected close protocol |
| [0020](decisions/0020-function-values.md) | Function values: non-capturing references to top-level functions, `(effect T, ...): R` types without labels, positional calls, parenthesized non-identifier callees, one indirect call |
| [0021](decisions/0021-protocols-and-generic-functions.md) | Protocols and monomorphized generic functions |
| [0022](decisions/0022-generic-types-and-layout-intrinsics.md) | Generic structs/enums and runtime-only typed layout operations |
| [0023](decisions/0023-library-concurrency.md) | Concurrency as a source prelude, with closed compatibility/transfer metadata and native platform validation |
| [0024](decisions/0024-library-optional-and-result.md) | `Optional` and `Result` as role-bound library enums |
| [0025](decisions/0025-library-collection-capabilities.md) | Borrowed element access and conditional ownership for library collections |
| [0026](decisions/0026-library-array.md) | `Array` as a library struct |
| [0027](decisions/0027-library-dict.md) | `Dict` as a library struct |
| [0028](decisions/0028-ir-opcode-set.md) | A smaller IR opcode set described by one table (accepted, in implementation) |
| [0029](decisions/0029-contracts-and-owned-host-resources.md) | Prelude contracts, host queries and clocks, and noncopyable native resource owners |
| [0030](decisions/0030-literal-patterns-are-not-promoted.md) | Literal patterns match only their own type; no implicit Optional promotion (accepted, implemented) |
| [0031](decisions/0031-equatable.md) | Equality through a compiler-known `Equatable` protocol: opt-in derived conformances and `== nil` presence test (implemented and validated) |
| [0032](decisions/0032-tcp-read-queue.md) | Fixed-membership TCP read readiness over owned connections (provisional) |
| [0033](decisions/0033-native-library-names.md) | Logical native library names and platform-specific link inputs (accepted) |
| [0034](decisions/0034-fern-local-dependency-identity.md) | Physical identity for fern local path dependencies (proposed) |
| [0035](decisions/0035-fern-compiler-discovery.md) | Fern compiler precedence and macOS native Debug without `dsymutil` (pending macOS acceptance) |
| [0036](decisions/0036-fern-remote-package-locking.md) | Remote package identity, integrity, locking, and offline/frozen modes (proposed) |
| [0037](decisions/0037-fern-cache-publication.md) | Cache input identity, generation publication, and anchored cleanup (proposed) |
| [0038](decisions/0038-scoped-native-memory.md) | Scoped native byte extents, explicit adapters, and resource ownership |
| [0039](decisions/0039-non-escaping-views.md) | Non-escaping `StringView` and `Span<T>` views with compiler-tracked dependencies (proposed) |
| [0041](decisions/0041-numeric-float-integer-conversions.md) | Explicit `Int <-> Float/Double` and `Float <-> Double` conversions with exact IEEE 754 bounds checks (accepted, implemented) |
| [0042](decisions/0042-trailing-collection-blocks.md) | Expected-return-type generic inference and fixed-rule `@collect` trailing blocks for declarative tree building (proposed) |
| [0043](decisions/0043-ui-platform-hal-and-scene-abi.md) | Desktop UI Platform HAL C ABI, generational handles, event wire layout, and `sokol_gfx` instanced GPU primitive layouts (accepted, M0) |
| [0048](decisions/0048-ios-target-and-object-output.md) | iOS target platform (`@platform(ios)` / `@platform(darwin)`), `--target` cross-compilation, and `--emit-object` output (accepted, Phase 1) |
| [0049](decisions/0049-mobile-ui-hal-and-host-driven-appdriver.md) | Mobile UI PlatformHAL extensions (Safe Area, touch, lifecycle) and `AppDriver` / iOS thread-synchronized architecture (accepted) |
| [0050](decisions/0050-udp-networking.md) | Provisional IPv4 UDP networking in `System`: opaque `UdpSocket`, `UdpDatagram`, `MessageTooLong`, bounded waits, `udpPoll`, and buffer sizing (proposed) |

## Conventions

- Keep one topic per document and link instead of duplicating.
- Keep design explanations beside the rules they motivate; do not repeat
  normative rules in separate design documents.
- Keep implementation details and measurements out of normative rules, and
  distinguish proposed features from implemented ones.
- Keep short-lived plans current; delete obsolete implementation plans.
- Use repository-relative links and verify them when deleting source areas.