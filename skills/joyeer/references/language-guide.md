# Joyeer language guide for the implemented subset

Use the [supported-feature boundary](supported-features.md) with this guide.
The linked examples are complete programs verified against the compiler.

## Bindings, functions, defaults, and `@collect`

- Prefer `let name = expr` for immutable locals and `var name = expr` for
  mutable locals. Explicit annotations use `let name: Int = expr`.
- Top-level `let` constants require an explicit type and a compile-time
  initializer (`Bool`, numbers, `String`, and nested arrays of those, up to
  1 MiB). Mutable global `var` and top-level executable statements do not exist.
- Functions use `func add(left: Int, right: Int): Int { ... }` and are called
  with mandatory labels: `add(left: 20, right: 22)`. Result types follow `:`,
  not `->`; omitting the result type returns `Void` (`()`).
- Native entry points are `func main()` (returns `Void`, exit 0) or
  `func main(args: [String]): Int` (args exclude the executable name; return
  status must be in `0..255`).
- **Default parameter values:** `borrowing` (non-linear) and `consuming`
  parameters on functions and methods may declare defaults (`= expr`),
  evaluated freshly per call in declaration order. Callers may omit any
  defaulted parameter while keeping supplied arguments labeled and in order:

```joyeer
func connect(host: String = "127.0.0.1", port: Int = 8080): String {
    return "\(host):\(port)"
}

let a = connect()
let b = connect(port: 9000)
```

- **Trailing `@collect` collection blocks:** a final `[T]` parameter
  (`borrowing` or `consuming`, non-linear, non-`Void`) may carry `@collect`,
  letting callers supply a trailing `{ ... }` block whose element expressions,
  `[T]` splices, `if`/`match`, and `for`/`while` loops accumulate into `[T]`:

```joyeer
func list(title: String, @collect items: [String] = []): [String] {
    var out = [title]
    for item in items { &out.append(element: item) }
    return out
}

let rows = list(title: "Specs") {
    "preamble"
    for i in 1...2 { "chapter \(i)" }
}
```

## Control flow

- Use braces for `if`, `else if`, `else`, `while`, and `for`; parentheses around
  conditions are unnecessary. `if` and `match` are also expressions when all
  branches produce a value.
- `for x in source { ... }` iterates by value over:
  - arrays `[T]` (copyable `T`; iterating a variable copies the array first —
    for large arrays or noncopyable elements, use an indexed `while` loop),
  - `String` bytes (`UInt8`),
  - integer ranges `a..<b` (half-open) and `a...b` (inclusive, overflow-safe at
    type max).
  `for &x in` and `for` over dictionaries are not implemented.
- Compound assignments (`+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`,
  `>>=`) work on locals, `inout` parameters, struct fields, and array elements
  (not dictionary elements): `total += 1`, `&counter.value += 1`, `&xs[0] += 1`.
- Unlabeled `break` and `continue` target the nearest loop and run cleanup for
  exited scopes. Boolean `!`, short-circuit `&&`, and `||` work as expected.

See [hello.joyeer](../examples/hello.joyeer).

## Modules and imports

A module is a named explicit set of source files compiled as one unit.
Directories do not define modules or namespaces. A dot-qualified name such as
`acme.config` is an opaque logical identity, not a parent/submodule tree.

Imports precede declarations and apply only to their own file:

```joyeer
import Foundation
import System
import acme.config
```

Public imported declarations are accessible by short name (`Record`,
`Record(...)`, `describe()`, `Choice.First`) as well as qualified
(`acme.config.describe()`). Lexical, current-module, and prelude names take
precedence; ambiguous imported short names must be module-qualified.
Visibility is `private` (file), `internal` (default, module), or `public`
(cross-module). Aliases (`as`), wildcards, and re-exports are not supported.

## Scalars, casts, strings, and interpolation

- Integer types: `Int`/`UInt` (64-bit), `Int8`/`Int16`/`Int32`/`Int64`,
  `UInt8`/`UInt16`/`UInt32`/`UInt64`. Floating types: `Float` (32-bit),
  `Double` (64-bit). `Bool` (`true`/`false`), `Void` (`()`).
- Literals support `0x` hex, `0b` binary, `0o` octal, single `_` separators
  (`1_000_000`), float exponents (`1.5e-3`), and ASCII byte literals `b'A'`
  (`UInt8`). Without contextual type, integers default to `Int` and floats to
  `Double`. No implicit numeric conversions exist.
- Explicit numeric conversions:
  - `x as T`: checked int-to-int and float-to-int (truncates toward zero;
    traps on out-of-range/`NaN`/infinity); IEEE round-to-nearest-even to float.
  - `x &as T`: integer-only wrapping/truncating/sign-or-zero-extending cast
    (never traps).
  - `x as? T`: fallible conversion returning `Result<T, ConversionError>`
    (`.Err(.OutOfRange)` wherever `as` would trap).
- Byte helpers: `byteToInt(value: b)` and `byteToString(value: b)`.
- Bitwise operators on integers: `&`, `|`, `^`, `~`, `<<`, `>>` (shift count
  may be any integer type; negative or `>= bitWidth` traps).
- `String` is **byte-indexed** (`s.count` is bytes, `s[i]` is read-only
  `UInt8`), supports `+` concatenation, `==`/`!=`/`<` comparisons, and
  `s.utf8()` returning an independent owned `[UInt8]`. Escapes: `\n`, `\r`,
  `\t`, `\"`, `\\`, `\0`.
- **String interpolation:** `"\(expr)"` formats `String`, any signed/unsigned
  integer (note `UInt8` prints as decimal `0`..`255`; use `byteToString(value:)`
  for a single byte), `Float`, `Double`, and `Bool`. Interpolation is not a
  compile-time constant and cannot appear in `match` literal patterns.
- `print(value:)` prints primitives and `String` (not arbitrary structs/enums).

## Structs, enums, methods, and `deinit`

- Structs are value types with synthesized memberwise initializers (no user
  `init` bodies): `Point(x: 1, y: 2)`. Mutate fields with `&p.x = 3`.
- Methods live inside `struct`/`enum` bodies or same-module `extension Type`
  (including generic `extension Box<T>`). Receivers are `borrowing` (default),
  `mutating`, or `consuming`. Always access fields as `self.field`; `Self`
  aliases the enclosing type.

```joyeer
struct Counter {
    var value: Int
    func read(): Int { return self.value }
    mutating func bump(by delta: Int = 1) { &self.value += delta }
    consuming func finish(): Int { return self.value }
}
```

- Payload enums: `enum Status { Empty, Value(Int), Failure(String) }`.
  Construct `.Value(42)` from context; match exhaustively with `match x { ... }`
  using `=>`.
- A `struct` may declare one `deinit() { ... }` (no parameters, no visibility).
  It runs once on scope exit, overwrite, or consumed drop before fields are
  destroyed in reverse order. Any `deinit` struct (and any aggregate/container
  holding one) is **noncopyable**.

## Ownership, access, and rvalue `consume` elision

| Parameter convention | Declaration | Call site (place) | Call site (rvalue temporary) |
|---|---|---|---|
| `borrowing` (default) | `x: String` | `x: text` | `x: "hi"` |
| `inout` | `x: inout Int` | `x: &count` | *(not allowed)* |
| `consuming` | `x: consuming String` | `x: consume text` | `x: "hi"` (omit `consume`) |
| `initializing` | `out: initializing String` | `out: &text` | *(not allowed)* |

- `&` is required for `inout`/`initializing` arguments, `mutating` receivers
  (`&counter.bump()`), and mutable field/subscript projections (`&p.x = 1`,
  `&xs[0] = 2`), **not** for plain local reassignment (`n = n + 1`).
- `consume` is required when moving out of a **place expression** (local,
  parameter, constant, field, subscript) into a `consuming` parameter or
  receiver (`consume counter.finish()`). Non-place **rvalue temporaries**
  (literals, constructors, call results, `if`/`match` expressions) omit
  `consume` — except stored-receiver methods like `JoinHandle.join()`,
  `ChannelSender.close()`, `ChannelReceiver.close()`, and `Array.consumeEmpty()`,
  which require a place receiver.
- Exclusivity: never overlap an `inout`/`consuming`/`initializing` access with
  another access to the same variable or array in one call (distinct struct
  fields like `&p.x` and `p.y` are disjoint).
- Returning a noncopyable local requires an explicit `return value` (not a bare
  trailing expression). Move a noncopyable enum payload via `match consume x`
  or matching an owned temporary.

See [ownership-and-errors.joyeer](../examples/ownership-and-errors.joyeer).

## Containers, `?`, and `??`

- **Arrays** `[T]` / `Array<T>`: `[1, 2]`, typed empty `[]`, `xs.count`,
  `xs[i]`, `&xs[i] = v`, `&xs.append(element: v)`, `&xs.removeLast()` (returns
  `Optional<T>`, moves out noncopyable/linear elements), `consume xs.consumeEmpty()`.
- **Dictionaries** `[K: V]` / `Dict<K, V>`: `["a": 1]`, typed empty `[:]`.
  Keys must be `Int`, `Bool`, `UInt8`, or `String`. Insert/update with
  `&d["a"] = 1`. Use `d.get(key: "a")` for an owned `Optional<V>` (strict
  `d["a"]` traps if missing).
- **Optional** `T?` / `Optional<T>`: `nil` / `.None`, implicit wrapping or
  `.Some(v)`. Compare presence on any optional with `x == nil` or `x == .None`.
- **Result** `Result<T, E>`: `.Ok(v)` and `.Err(e)` (unit success is `.Ok(())`).
- **Postfix `?`:** unwraps `.Some`/`.Ok` or returns `.None`/`.Err(e)` early
  inside functions with matching `Optional` or `Result<_, E>` return type.
- **Coalescing `??`:** right-associative fallback for both `Optional<T>` and
  `Result<T, E>`. The right operand may be a fallback value, another
  `Optional`/`Result`, or a diverging `Never` expression (`return`, `fatalError`):

```joyeer
let port = parsePort(text: raw) ?? 8080
let head = readHeader(conn: c) ?? return .Err(.Invalid)
let cfg = loadConfig(path: p) ?? fatalError(message: "missing config")
```

`??` is rejected on linear operands (use `match`); for noncopyable unwrapped
`T`, pass an owned temporary or `consume a ?? b`.

See [collections.joyeer](../examples/collections.joyeer).

## Equality (`Equatable`)

`==` and `!=` require operands conforming to prelude `Equatable`. Primitives,
`String`, and `Void` conform automatically; `T?`, `Result<T, E>`, and `[T]`
conform when their payloads do. For user types in the same module:

```joyeer
struct Point {
    let x: Int
    let y: Int
}
extension Point: Equatable {}   // compiler-derived structural equality

struct Tag {
    let id: Int
    let note: String
}
extension Tag: Equatable {
    func equals(other: Self): Bool { return self.id == other.id }
}
```

## Generic types, protocols, and function values

- **Generic structs/enums and extensions:** `struct Box<T> { var value: T }`,
  `enum Tree<T> { Leaf(T), Node([Tree<T>]) }`, `extension Box<U> { ... }`.
  Type arguments are inferred from constructor/case arguments or expected types
  (`Box<Int>(...)` is not an expression form).
- **Protocols and generic functions:**

```joyeer
protocol Measurable {
    func size(): Int
}

func totalSize<T: Measurable>(items: [T]): Int {
    var sum = 0
    var i = 0
    while i < items.count {
        sum += items[i].size()
        i += 1
    }
    return sum
}
```

  Type parameters are noncopyable unless constrained by `Copyable`
  (`<T: Measurable & Copyable>`). Open type parameters can also be inferred from
  an expected return type.
- **Function values:** `(E T, ...): R` (unlabeled parameters, explicit result).
  A top-level function name used without calling it is a copyable value; call
  positionally with `f(x, &y, consume z)`, or `(obj.callback)(x)` for fields
  and elements. Closures, methods, builtins, generics, and `main` are not
  function values.

## Contracts

Prelude functions always active in Debug and Release (trapping without
unwinding):

```joyeer
assert(condition: count >= 0, message: "negative count")
precondition(condition: index < items.count, message: "index out of bounds")
fatalError(message: "unreachable state")   // returns Never
```

## Concurrency: tasks and channels

```joyeer
func double(value: consuming Int): Int { return value * 2 }

func main() {
    let handle = spawn(function: double, input: 21)
    let answer = consume handle.join()
    print(value: "answer = \(answer)")
}
```

- `JoinHandle<R>` is **linear**: every handle must be ended with
  `consume h.join()` on every path. Drain `[JoinHandle<R>]` with
  `&handles.removeLast()` and end the empty array with
  `consume handles.consumeEmpty()`.
- Bounded single-sender / single-receiver channels: declare uninitialized
  `var tx: ChannelSender<Int>` and `var rx: ChannelReceiver<Int>` on separate
  lines, then call `channel(capacity: 8, sender: &tx, receiver: &rx)`. Use
  `tx.send(value: consume v)`, `rx.receive()`, `waitForChannel(receivers: rxs)`,
  and `consume tx.close()` / `consume rx.close()`. Both ends are noncopyable
  and close automatically on drop.
- A program that calls `spawn` cannot call or reference `System.runProcess` or
  `System.startProcess`.

## Standard modules (`Foundation`, `System`, `Benchmark`, optional `Compression`/`UI`)

Import standard modules directly (no manifest path needed when using the
toolchain's staged `lib/`):

### `Foundation` (`import Foundation`)

```joyeer
substring(text: String, start: Int, end: Int): String
decimalString(value: Int): String
isValidUtf8(text: String): Bool
crc32(bytes: [UInt8]): UInt32
crc32Update(checksum: UInt32, bytes: [UInt8]): UInt32
sha256(bytes: borrowing [UInt8]): String?
sha256Start(): Sha256State
sha256Update(state: inout Sha256State, bytes: borrowing [UInt8]): Bool
sha256UpdateRange(state: inout Sha256State, bytes: borrowing [UInt8], start: Int, count: Int): Bool
sha256Digest(state: borrowing Sha256State): String
```

### `System` (`import System`)

- **Platform & paths:** `isWindows(): Bool`, `joinPath(base:path:)`,
  `pathDirectory(path:windows:)`, `normalizedAbsolutePath(path:)`.
- **Whole/bounded files & directories:**
  `readFile(path:): Result<String, IOError>` (legacy),
  `readFileUtf8(path:)`, `readFilePrefix(path:maximumBytes:)`,
  `writeFileNew(path:contents:)`, `replaceFile(source:destination:)`,
  `createDirectory(path:)`, `listDirectory(path:)`, `fileKind(path:)`
  (`.File`, `.Directory`, `.Symlink`, `.Other`), `isExecutableFile(path:)`,
  `removeFile(path:)`, `removeDirectory(path:)`.
- **Owned sequential I/O (noncopyable, deterministic `deinit`):**
  `openFileRead(path:)` -> `FileReader`, `readFileChunk(file:maximumBytes:)`,
  `closeFileReader(file:)`; `openFileNew(path:)` -> `FileWriter`,
  `writeFileChunk(file:contents:)`, `closeFileWriter(file:)`;
  `openDirectory(path:)` -> `DirectoryReader`, `nextDirectoryEntry(directory:)`,
  `closeDirectory(directory:)`.
- **Standard streams:** `writeStderr(contents:): Result<Void, StderrError>`,
  `readStdinLine(maximumBytes:): Result<String, StdinError>`.
- **Host queries & clocks:** `environmentVariable(name:): Result<String?, HostQueryError>`,
  `currentDirectory()`, `executablePath()`, `monotonicMilliseconds()`,
  `monotonicNanoseconds()`, `wallClockMilliseconds()`.
- **Processes (cannot combine with `spawn`):**
  `runProcess(executable:arguments:workingDirectory:): Result<ProcessStatus, ProcessError>`,
  `startProcess(executable:arguments:workingDirectory:): Result<ChildProcess, ProcessError>`,
  `waitProcess(child: consuming ChildProcess): Result<ProcessStatus, ProcessError>`.
  No `PATH` search or shell; `ProcessStatus` is `.Exited(code)` or `.Signaled(signal)`.
- **Error formatting:** `fileSystemMessage(error:)`, `hostQueryMessage(error:)`,
  `processMessage(error:)`, `processStatusMessage(status:)`.
- **IPv4 TCP (provisional):** `tcpListen(address:port:backlog:)`,
  `tcpLocalPort(listener:)`, `tcpAccept(listener:timeoutMillis:)`,
  `tcpConnect(address:port:)`, `tcpConnectWithin(address:port:timeoutMillis:)`,
  `tcpReceive(connection:maximumBytes:timeoutMillis:)`,
  `tcpSend(connection:contents:)`, `tcpSendWithin(connection:contents:timeoutMillis:)`,
  `tcpPoll(connections:listeners:timeoutMillis:)`,
  `tcpCloseConnection(connection:)`, `tcpCloseListener(listener:)`, and
  `TcpReadQueue` (`tcpOpenReadQueue`, `tcpReadQueueWait`, `tcpReadQueueReceive`,
  `tcpReadQueueSendWithin`, `tcpReadQueueCloseCurrent`).

See [read-file.joyeer](../examples/read-file.joyeer).

## Common authoring pitfalls

- **No semicolons `;` and no `let _ = ...`:** separate declarations, struct
  fields, and statements with newlines (`;` is rejected by the lexer), and name
  intentionally unused locals with a leading underscore (`let _ignored = ...`)
  instead of bare `_` (bare `_` is valid in `match` arms and `for _ in`).
- **Reserved words:** do not use `result`, `class`, `trait`, `async`, `await`,
  `actor`, `throws`, `try`, `catch`, `defer`, `is`, `macro`, `invariant`,
  `unsafe`, `package`, or `Any` as identifiers.
- **No `&` on plain local assignment:** write `x = x + 1` or `x += 1`, not
  `&x = x + 1`. Use `&` on fields (`&s.x = 1`), subscripts (`&a[i] = 1`),
  `inout`/`initializing` arguments, and `mutating` receivers.
- **Parenthesize `consume`/`&` method calls inside expressions:** when using a
  `mutating` or `consuming` method call as an operand, call argument, or before
  `?`, bind it first or parenthesize it (`(consume c.finish()) == 16`,
  `(&xs.removeLast())`).
- **Always write `self.field` inside methods** — bare `field` will not resolve.
- **Type inference on empty literals and bare enum cases:** annotate `let a: [Int] = []`,
  `let d: [String: Int] = [:]`, and `let opt: Int? = nil` when there is no
  enclosing expected type.
- **String bytes are `UInt8`, read-only:** `text[i]` is `UInt8`; interpolating
  `"\(text[i])"` prints a number, not a character (use `byteToString(value: text[i])`).
- **Avoid quadratic `s = s + chunk` loops on large text:** accumulate chunks in
  `[String]` and join pairwise when building large outputs.
