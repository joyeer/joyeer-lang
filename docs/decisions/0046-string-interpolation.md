# 0046: String interpolation (`"\(expr)"`)

- Status: accepted (2026-12-04), after `language-designer` review whose findings (B1–B5, R1–R5) are folded in below
- Spec: amends [§1.5 / §1.7](../../specs/01-lexical.md#17-string-interpolation),
  [§5.13](../../specs/05-expressions.md#513-string-interpolation),
  [§20.10](../../specs/20-protocols.md),
  [Appendix A](../../specs/appendix-a-reserved.md), and
  [Appendix C](../../specs/appendix-c-grammar.md)

## Context

[§1.7](../../specs/01-lexical.md#17-string-interpolation-) already reserves
`"\(expr)"` string interpolation syntax for built-in printable types, and both
[plan 0014](../plan/0014-systems-language-readiness.md) Phase 3 and
[plan 0017](../plan/0017-desktop-ui-framework.md) Phase 3 identify it as a core
ergonomics prerequisite. Without interpolation, every Joyeer application —
including `example/ui-m2-counter`, `example/ui-m2-file-viewer`, and `lib/UI/text.joyeer` —
has to write ad hoc `formatInt` helpers and chain `+` concatenations just to display
numbers or labels (`"Count: " + formatInt(value: state.count)`).

## Options considered

1. **Keep manual `formatInt` + `+` concatenation.**
   - Noisy, duplicates decimal formatting in every user module, and diverges from
     `print`'s existing built-in formatting rules. Rejected.
2. **Wait for a general `Display` protocol before implementing `"\(expr)"`.**
   - Unnecessarily couples basic string formatting to protocol dispatch / associated
     design decisions, delaying UI and systems ergonomics. Rejected.
3. **Implement §1.7 `"\(expr)"` for built-in printable types now, leaving `Display` extensible later (chosen).**
   - Matches §1.7's reserved design directly: built-in printable types (`String`,
     signed/unsigned integers `Int`/`Int8`/`Int16`/`Int32`/`Int64`/`UInt`/`UInt8`/
     `UInt16`/`UInt32`/`UInt64`, `Float`, `Double`, `Bool`) format identically to
     `print(value:)` ([lib/Runtime/core/print.joyeer](../../lib/Runtime/core/print.joyeer)).
   - When a future `Display` protocol is accepted, `"\(expr)"` naturally extends to
     any `Display` conformer without breaking any program written today.

## Decision

### 1. Lexical & syntactic grammar (§1.5, §1.7, Appendix C)

```ebnf
string_literal          ::= '"' string_item* '"'
string_interpolation    ::= '"' string_item* ( '\(' expression ')' string_item* )+ '"'
string_item             ::= escape | <any unicode except '"', '\', LF, CR>
```

- `string_interpolation` is an alternative of `primary_expr` (not `literal`), so
  `match` literal patterns, `@c_extern`/`@c_export`/`@c_data` symbol names,
  `joyeer_intrinsic_literal_address`/`joyeer_intrinsic_symbol_address`, and
  top-level `let` constant initializers require plain `string_literal` tokens.
- **Lexical mode stack:** On `\(` inside a string literal, the lexer pushes an
  interpolation frame with parenthesis depth `0` and lexes ordinary expressions
  (tracking `(`/` )` depth, allowing newlines, `//` line comments terminated by
  newline, nested `/* ... */` block comments, nested string literals, and nested
  string interpolations). When `)` brings depth to `0`, the frame pops and the
  lexer resumes scanning literal string text.
- **Escapes & byte literals:** Escapes scan left to right: `"\\(x)"` is a plain
  `string_literal` with content `\(x)`, while `"\\\(x)"` is a
  `string_interpolation` beginning with a literal `\`. Inside byte literals
  `b'...'` (and future char literals `'...'`), `\(` is not interpolation and
  remains `lexer.invalid-byte-escape`.
- **Nesting & trailing blocks:** Each `\(...)` counts as one level toward the
  100-level parser nesting limit (`parser.nesting-too-deep`), and acts as a
  delimiter re-enabling trailing `@collect` blocks inside `if`/`while`/`for`/
  `match` headers (§5.6.2).
- Empty interpolation `"\()"` is `parser.expected-expression`; unclosed `\(` at
  EOF or unescaped line breaks inside literal segments are
  `lexer.unterminated-string`; interpolation in a `match` pattern is explicitly
  reported as `parser.expected-pattern`.

### 2. Typing, formatting, and ownership (§5.13)

- A `string_interpolation` expression **always has static type `String`** (even
  when an interpolated expression has type `Never`, while control-flow analysis
  still treats it as diverging, preserving orthogonality with §2.9 and §20.4.1).
- Every interpolated expression `e_i` is checked with no expected type (numeric
  literals default to `Int`/`Double` per §2.8; `nil`/`.Case`/`[]`/`[:]` report
  `type-checking.missing-contextual-type` without a secondary error).
- Admitted operand types:
  - `String` (verbatim)
  - Signed integers (`Int`, `Int8`, `Int16`, `Int32`, `Int64`): base-10 decimal
    with leading `-` when negative (identical to `printInteger`)
  - Unsigned integers (`UInt`, `UInt8`, `UInt16`, `UInt32`, `UInt64`): base-10
    decimal (identical to `printUnsigned` / `printByte`; in particular `UInt8`
    formats as `0`..`255`, not as an ASCII character — use `byteToString(value:)`
    for a single byte)
  - `Float` (`%.9g`, 9 significant digits) and `Double` (`%.17g`, 17 significant
    digits), byte-for-byte identical to `printFloat`/`printDouble` (Decision 0010)
  - `Bool` (`"true"` / `"false"`)
  - `Char` (UTF-8 encoded scalar, when implemented)
  - `Never` (diverging; subsequent segments/expressions are unreachable)
- Any other type (including `Void`, `Optional`, `Result`, structs, enums,
  arrays, dicts, functions, type parameters, and linear types) is rejected with
  `type-checking.invalid-interpolation-operand`.
- **Evaluation order, borrowing & exclusivity:** Segments and expressions
  evaluate strictly left to right. Each `e_i` is a borrowing context (`"\(consume s)"`
  is `type-checking.invalid-consume-argument`, while consuming method calls /
  call arguments inside `e_i` remain valid). Each `e_i` completes before the next
  begins, so later segments may borrow or mutate storage accessed earlier
  (`"\(bump(n: &x)) \(x)"`, `"\(s) \(mutate(s: &s))"`). Single-piece `"\(s)"`
  produces an independent owned `String`, and any borrowed `String` followed by
  another interpolated expression is materialized before the next expression runs
  (avoiding UAF if the next expression mutates `s`).
- **Restrictions:** Rejected in runtime core units (`--runtime-core-module`,
  §19.4.7, `type-checking.managed-type-in-core-unit`), while allowed in ordinary
  `--runtime-module` units. Not a compile-time constant (`lowering.invalid-constant`).

### 3. Runtime & IR lowering (Decision 0028 bridge)

- Add 5 `@c_export` helpers in `lib/Runtime/core/text.joyeer` (declared in
  `lib/Runtime/include/joyeer/runtime.h`, reusing `formatFloat`/`formatDouble`):
  - `joyeer_int_to_string_abi(output: Int, value: Int): Void`
  - `joyeer_uint_to_string_abi(output: Int, value: UInt64): Void`
  - `joyeer_float_to_string_abi(output: Int, value: Float): Void`
  - `joyeer_double_to_string_abi(output: Int, value: Double): Void`
  - `joyeer_bool_to_string_abi(output: Int, value: Bool): Void`
- Expose 5 optional `@compiler_role` private wrappers in `lib/Runtime/collections.joyeer`
  (matching Decision 0028 stage 3): `string_format_int`, `string_format_uint`,
  `string_format_float`, `string_format_double`, and `string_format_bool`.
- Lower `StringInterpolationExprSyntax` left to right via these roles and
  `string_concat`, destroying superseded intermediate accumulator buffers
  immediately after each concatenation while keeping the current accumulator
  owned so early exits (`return`/`?`) never leak. No new IR opcodes or
  `joyeer-backend` C ABI changes are required.

## Consequences

- Eliminates boilerplate `formatInt` helpers across `lib/UI` and all UI examples.
- Keeps formatting 100% consistent with `print(value:)`.
- Zero overhead on plain string literals (still a single `stringLiteral` token).
- Forward-compatible with a future `Display` protocol.

## Evidence

- Matches the syntax and type list reserved in [§1.7](../../specs/01-lexical.md#17-string-interpolation-).
