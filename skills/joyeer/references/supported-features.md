# Supported features and compatibility boundary

## Baseline

This skill accompanies the Joyeer compiler whose CMake project version is
`0.0.1` and the Joyeer-written project manager `fern 0.1.0`. The draft
specification's version label is not a released compiler version, and `joyeer`
itself has no `--version` or `--help` option (`fern --version` / `fern --help`
do exist). Versions and manifest schemas remain at their initial values during
pre-release development; an older binary with the same version may lack newer
features. If provenance is unknown, say so and validate a minimal program
before relying on newer syntax.

The references and examples in this skill are self-contained. They do not
require a source checkout, internet access, or access to a moving branch.

## Implemented surface

| Area | Current surface |
|---|---|
| Programs | Legacy single-file or named explicit compilation units; typed functions; recursion; one root `func main()` returning `Void` or `func main(args: [String]): Int` (exit status in `0..255`) |
| Modules | Named source-file sets; file-local `import` with unambiguous public short names and qualified lookup; `private` / `internal` (default) / `public`; dependency-cycle and exposed-type checks; per-file spans and debug scopes |
| Bindings and values | Function-local `let` and `var`; `Bool`, `Int`/`UInt` (64-bit), signed/unsigned 8/16/32/64-bit integers, `Float`, `Double`, `String`, and unit `()` / `Void`; top-level `let` constants with explicit types (`Bool`, numbers, `String`, nested arrays of those, up to 1 MiB) |
| Literals and numeric casts | Decimal, hex (`0x`), binary (`0b`), octal (`0o`) integer literals, floating literals with exponents, single `_` digit separators, ASCII byte literals `b'A'` (`UInt8`); explicit `x as T` (checked int-to-int and float-to-int, IEEE round-to-nearest-even to float), `x &as T` (wrapping/truncating int-only), and `x as? T` (`Result<T, ConversionError>`) |
| Expressions | Labeled calls, default parameter values (`= expr`), trailing `@collect` collection blocks, member access, subscripts, postfix `?`, right-associative `??` coalescing (`Optional` and `Result`, including `Never` fallbacks), `"\(expr)"` string interpolation, checked signed / wrapping unsigned arithmetic, float `+ - * /`, comparisons, `!` / `&&` / `||`, string `+`, compound assignment (`+=` `-=` `*=` `/=` `%=` `&=` `\|=` `^=` `<<=` `>>=`; not on `Dict` subscripts), and integer bitwise `& \| ^ ~ << >>` |
| Control flow | `if`, `else if`, `else`, `while`, `for x in` over arrays, `String` bytes, and integer ranges (`a..<b`, `a...b`), unlabeled `break` / `continue`, `return`, and exhaustive `match` |
| Aggregates | Concrete and generic `struct`s and payload `enum`s with compiler-managed value copying and deterministic destruction |
| Methods and extensions | Non-generic methods in `struct`/`enum` bodies and same-module `extension Type { ... }` (including `extension Box<U> { ... }`); `borrowing` (default), `mutating`, `consuming` receivers; `self` and `Self`; call markers `&recv.m()` and `consume recv.m()`; fields must be written `self.field` |
| Parameters and access | Default/explicit `borrowing`, `inout`, `consuming`, `initializing`; mandatory `&` for `inout`/`initializing`; mandatory `consume` on place expressions passed to `consuming` (rvalue temporaries omit `consume`); exclusivity checks; `borrowing` (non-linear) and `consuming` default values; final `@collect` `[T]` parameter |
| `deinit` and noncopyable types | Structs may declare one `deinit() { ... }` (runs once on scope exit, overwrite, or consumed drop, before reverse-order field destruction). A `deinit` struct and anything holding one is noncopyable: move with `consume x`, extract from arrays with `&a.removeLast()`, match payloads via owned temporaries or `match consume x`. Discarded noncopyable places are read-only, not copied |
| Containers (library roles) | `Array<T>` / `[T]` (`count`, `append(element:)`, `removeLast()`, `consumeEmpty()`), `Dict<K, V>` / `[K: V]` (`count`, `get(key:)`, strict subscript; keys are `Int`, `Bool`, `UInt8`, or `String`), `Optional<T>` / `T?`, and `Result<T, E>` (including `Result<Void, E>` with `.Ok(())`) |
| Equality (`Equatable`) | `==` and `!=` via prelude `Equatable`: built-in conformers (`Int*`, `UInt*`, `Bool`, `Float`, `Double`, `String`, `Void`), hand-written `extension X: Equatable` (`func equals(other: Self): Bool`), derived `extension X: Equatable {}`, conditional `T?`, `Result<T, E>`, and `[T]`; `x == nil` / `x == .None` work on any optional. `Dict` and linear types never conform |
| Protocols and generics | Top-level `protocol` declarations, explicit same-module conformances, generic top-level functions (`<T: P & Copyable>`), generic `struct`/`enum` types and extensions; monomorphized static dispatch; type-argument inference from call arguments and expected return types. Type parameters are noncopyable without `Copyable` and cannot be linear or `Never` |
| Function values | `(E T, ...): R` unlabeled function types; top-level functions used as values and called positionally (`f(x, &y, consume z)`); fields/elements/results called via `(s.f)(x)`. Copyable, never linear; no closures, methods, builtins, generics, or root `main` |
| Concurrency | Source-prelude `spawn(function: work, input: ...)` returning linear `JoinHandle<R>` (`consume h.join()`; arrays of handles drain with `removeLast()` and end with `consumeEmpty()`). Bounded single-producer/single-consumer channels: `channel(capacity: n, sender: &s, receiver: &r)`, `send`, `receive`, `waitForChannel`, `consume end.close()`. Up to 256 unjoined tasks; `spawn` cannot be combined with `System.runProcess`/`startProcess` in the same program |
| Contracts and built-ins | Always-on `assert(condition:message:)`, `precondition(condition:message:)`, `fatalError(message:): Never`; primitive/string `print(value:)`, `byteToInt(value:)`, `byteToString(value:)` |
| `Foundation` module | Pure-Joyeer text (`substring`, `decimalString`, `isValidUtf8`) and digests (`crc32`, `crc32Update`, `sha256`, incremental `sha256Start`/`sha256Update`/`sha256UpdateRange`/`sha256Digest`) |
| `System` module | Platform query `isWindows()`, lexical path helpers, filesystem (`readFile`, `readFileUtf8`, `readFilePrefix`, `writeFileNew`, `replaceFile`, `createDirectory`, `listDirectory`, `fileKind`, `isExecutableFile`, `removeFile`, `removeDirectory`, `joinPath`), owned sequential `FileReader`/`FileWriter`/`DirectoryReader`, processes (`runProcess`, `startProcess`/`waitProcess`/`ChildProcess`), stdio (`writeStderr`, `readStdinLine`), host queries & clocks (`environmentVariable`, `currentDirectory`, `executablePath`, `monotonicMilliseconds`, `monotonicNanoseconds`, `wallClockMilliseconds`), and provisional IPv4 TCP (`tcpListen`, `tcpAccept`, `tcpConnect`, `tcpConnectWithin`, `tcpReceive`, `tcpSend`, `tcpSendWithin`, `tcpPoll`, `TcpReadQueue`, `tcpCloseConnection`, `tcpCloseListener`) |
| `Benchmark` & optional modules | `Benchmark` (in-process nanosecond benchmarking harness); optional `Compression` (classic ZIP creation/listing/bounded extraction); optional in-progress `UI` / `UI.PlatformHAL` (Windows-only GPU desktop UI) |
| Platform selection | `@platform(windows, linux, macos, posix)` on top-level functions selects the host variant; disjoint platforms and matching signatures are checked across variants |
| Output and diagnostics | Frontend validation, textual LLVM IR (`--emit-llvm`), native executables (`-o`), `-O0`..`-O3`, `-g0`/`-g`/`-gfull`/`-gauto`/`-gdwarf`/`-gcodeview`, `--report-instantiations` |

`--report-instantiations` prints every concrete generic function, struct, and
enum instance with its requiring call site and pre-optimization IR instruction
count. Implementation limits are 10,000 instances, type nesting / shortest-chain
depth 64, and 4,096 expanded type occurrences per argument.

## Do not generate these as supported features

- **Generic methods** (method-level `<T>`), `where` clauses, user-written
  conditional conformance, protocol inheritance/refinement, default protocol
  implementations, associated types, existential values (`any P`), or explicit
  call-site type arguments `f<Int>(...)`.
- **Classes, traits/interfaces, closures, `async`/`await`, actors**, multi-sender
  or unbounded channels, `select`, or detached tasks.
- **User-defined `init` bodies**, `deinit` on an `enum` or extension, explicit
  copy initializers, or user-defined `subscript` / `yield` accessors.
- **Implicit-`self` field access** (always write `self.field`), extensions of
  built-in types or types from another module, or stored properties in
  extensions.
- **General tuples or tuple destructuring** (only the unit value `()` / `Void`
  is supported).
- **`for &x in`** (inout iteration), **`for` over dictionaries**, labeled loop
  exits, `&&=` / `||=`, `is` type tests, match guards (`where`), range patterns,
  or alternative patterns.
- **Optional chaining `?.`** or **force unwrap `x!`**. Use `match`, `?`, or
  `??`.
- **User-extensible `Display`**, `Comparable`, `Hashable`, `Char` literals or
  `.chars()`, Unicode grapheme APIs, aggregate `print(value:)`, or top-level
  mutable globals / executable statements.
- **General user FFI / raw pointers / `unsafe`**: `@c_extern`, `@c_export`,
  `@c_data`, and layout intrinsics are restricted to toolchain-authorized
  runtime/native modules. `@spec` and `@property` annotations remain
  unimplemented.
- **Import aliases (`as`), wildcard imports, or re-exports**.
- **Networking beyond IPv4 TCP**: no UDP, IPv6, DNS host names, TLS, or
  async/nonblocking user sockets beyond `tcpPoll` and `TcpReadQueue`.
- **Compiler subcommands**: `joyeer build`, `run`, `test`, `init`, `--version`,
  and `--help` do not exist on `joyeer`; use the separate `fern` tool for
  project workflows.

## Important semantic and runtime limits

- `String.count` and `String[i]` operate on **bytes** (`UInt8`), not characters,
  and bytes are read-only (`&s[i] = b` is rejected). Strings and file reads may
  contain arbitrary bytes; valid UTF-8 is not enforced on string values
  (use `Foundation.isValidUtf8(text:)` when validation is required).
- Ordinary heap-backed copies recursively clone owned storage; there is no GC,
  ARC, or copy-on-write.
- `Dict` lookup is linear, and only `Int`, `Bool`, `UInt8`, and `String` are
  valid key types. `d[k]` traps on missing keys; use `d.get(key: k)` for an
  owned `Optional<V>`. Compound assignment (`+=`) is not supported on dictionary
  elements.
- Reading a noncopyable element in place via array subscript or `Dict.get` is
  not supported; move elements out of an array with `&a.removeLast()`.
- Returning a noncopyable local via a trailing expression is not yet supported;
  use an explicit `return value`.
- Checked signed integer arithmetic, shift counts (`< 0` or `>= width`),
  division/remainder by `0` or `Int.min / -1`, out-of-range `as` casts, and
  array bounds checks trap in every optimization mode. Unsigned `+`, `-`, `*`
  wrap modulo width.
- `System` paths and process arguments must be nonempty valid UTF-8 without
  NUL. Host filesystem calls are not a symlink sandbox. `runProcess` /
  `startProcess` do not search `PATH` or invoke a shell and cannot be used in
  any program that calls `spawn`.
- Entry points `func main(args: [String]): Int` must return an exit code in
  `0..255` (other values trap) and cannot use postfix `?` directly.
