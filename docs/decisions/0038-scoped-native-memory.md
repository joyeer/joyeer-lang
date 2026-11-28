# 0038: Scope of the toolchain native-memory boundary

- Status: accepted (2026-11-29); no new native representation or compiler behavior
- Spec: [§19.10 Scoped native memory](../../specs/19-c-interop.md#1910-scoped-native-memory),
  [§19.4.3–4](../../specs/19-c-interop.md#1943-restricted-buffer-imports),
  [§19.6](../../specs/19-c-interop.md#196-ownership-errors-and-control-flow)

## Context

The toolchain needs to call native services with explicit bounds and
ownership. Existing authorized buffer forms and small wrappers cover most
uses without exposing an address type or transferring foreign storage into a
Joyeer container.

## Decision

Keep the existing buffer ABI and explicit wrappers. They use ordinary access
effects and keep allocator and lifetime choices visible at the boundary, with
no new allocation or abstraction in the compiler. A generic region or pointer
type would also have to specify escape, aliasing, initialization, and
representation rules. The current use cases do not require one.

| Need | Supported boundary |
|---|---|
| Writable bytes and partial writes | Pass initialized `[UInt8]` exclusively with `pointer:`. Bound the native write extent in bytes by `count`, even for fixed-size or code-unit-sized writes. Publish only a prefix established to be valid; the array is not resized. |
| Scoped address and length | Use the existing pointer-and-count ABI, or bare pointers with explicit length arguments matching the native prototype. No storable region or automatic argument reordering. |
| Raw addresses and nullable pointers | No new pointer representation; existing `Int` addresses stay runtime-only. Empty buffers do not encode absence. Use a shim or an existing runtime address carrier for an explicit null; never lower `Optional` to a C pointer. |
| Native result ownership | Use managed outputs or copy out. At native ownership transfer, arrange one release with the matching deallocator, even on error. Never install foreign storage in a managed handle or add owned pointer results. |
| Native resource handles | Expose ownership only through a noncopyable wrapper. A consuming close takes over cleanup and reports failure without retrying a possibly recycled token. |
| C strings | Select encoding and termination explicitly; reuse already suitable storage or build it. A Joyeer borrow lasts only for the call. Retaining APIs need separately owned native storage. |
| Callbacks and cross-thread access | Keep only the existing runtime exceptions. No typed C callbacks, managed-buffer retention, cross-thread borrow, or general entry from foreign threads. |

Use exact scalar widths or C shims, not target-selected C type aliases
([§19.4.1](../../specs/19-c-interop.md#1941-target-c-data-models)). Native
link metadata belongs to the build: CMake supplies bootstrap link inputs;
fern follows [decision 0033](0033-native-library-names.md).
Aggregates by value, unions, bit-fields, variadic calls, `long double`,
and public FFI are outside this boundary. Any such extension needs a separate
design; none is a prerequisite for the scoped wrappers.

## Consequences

Source access is checked, but the compiler cannot verify that a C definition
matches its declared ABI, honors the extent, or does not retain an address.
The wrapper owns those obligations; this is not a compiler-enforced lifetime
or an expansion of native authorization.

`JoyeerCInterop.Buffers*`, `JoyeerCInterop.Pointers*`, and the `System` owned
resource tests exercise current wrapper patterns. See the
[native validation record](../impl/c-interop.md#native-validation-evidence)
for platform results; they do not prove safety of arbitrary native code.
