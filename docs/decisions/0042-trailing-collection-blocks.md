# 0042: Trailing collection blocks (`@collect`) and expected-type generic inference

- Status: accepted (2026-12-04), after `language-designer` review whose findings (B1–B8, R1–R3, Q1–Q2) are folded in below
- Spec: amends [§3.2.8](../../specs/03-declarations.md#328-trailing-collection-parameters-collect),
  [§5.6.2](../../specs/05-expressions.md#562-trailing-collection-block-calls),
  [§11](../../specs/11-annotations.md),
  [§20.2 / §20.3 / §20.4.1](../../specs/20-protocols.md),
  [Appendix A](../../specs/appendix-a-reserved.md), and
  [Appendix C](../../specs/appendix-c-grammar.md) (Part A superseded by [decision 0044](0044-expected-return-type-generic-inference.md))

## Context

Declarative tree construction — especially UI frameworks
([plan 0017](../plan/0017-desktop-ui-framework.md)), HTML/XML builders, and
structured document builders — wants to write nested trees cleanly without
passing explicit nested array brackets or repeating generic type arguments:

```joyeer
func view(state: CounterState): Element<CounterAction> {
    return View(styles: [.Height(100), .Padding(16), .Gap(12)]) {
        Text(value: "Count")
        Button(label: "+", onClick: .Increment)
        if state.count != 0 {
            Button(label: "Reset", onClick: .Reset)
        }
    }
}
```

Three small language gaps currently block this authoring style in Joyeer:

1. **No expected-return-type inference on generic function calls**
   ([§20.4.1](../../specs/20-protocols.md#2041-inference-of-type-arguments)).
   `Text(value: "Count")` returns `Element<A>`, but `A` does not appear in its
   arguments. `Button(label: "+", onClick: .Increment)` relies on `A` being
   known before resolving the contextual enum case `.Increment`. Generic struct
   initializers already infer type arguments from an expected type (§20.12.1),
   but generic functions do not.
2. **No trailing block call syntax** (`f(...) { ... }`, already reserved in
   [Appendix A](../../specs/appendix-a-reserved.md)).
3. **No structured element-collection block.** In an ordinary block, only the
   final expression is its value; preceding expressions are discarded, and
   `if` without `else` or `for` loops cannot contribute elements to a list.

Joyeer's goals constrain the solution:
- **Zero ARC / zero hidden allocations** beyond the single `[T]` being built.
- **One transparent way to do it** (§0.1 principle 4): avoid Swift's
  `@resultBuilder` protocol with 10+ overloaded static methods, exponential
  type-checker backtracking, and opaque diagnostics that confuse AI authors and
  human reviewers.
- **Ordinary ownership and exclusivity rules** (§4) must apply unchanged after
  desugaring.

## Options considered

1. **Swift-style `@resultBuilder` custom builder types.**
   - Allows arbitrary DSLs via `buildBlock`, `buildOptional`, `buildEither`,
     `buildArray`, etc.
   - Huge complexity surface (variadic/overloaded static methods, complex
     error recovery, heterogeneous tuple types). Violates Joyeer's "one way"
     and predictable-review philosophy. Rejected.
2. **Explicit array literals only (`children: [...]`).**
   - Works today with zero new syntax, but cannot express `if` or `for` inline
     inside a tree literal without breaking out into imperative `var items` +
     `&items.append(...)` statements, destroying declarative readability.
   - Kept as the always-available desugared form, but insufficient alone for
     SwiftUI/React-grade ergonomics.
3. **Expected-return-type generic inference + fixed-rule `@collect` trailing
   blocks (this proposal).**
   - Extend §20.4.1 generic function inference to unify undetermined type
     parameters against the enclosing expected type (matching §20.12.1).
   - Add a single parameter annotation `@collect` on a trailing `[T]` parameter
     and allow a trailing `{ ... }` block after a call's `(...)` (or directly
     after the callee when all other parameters are defaulted/absent).
   - Define **one fixed, syntactic-to-typed desugaring rule** that turns the
     block into `var $collected: [T] = []` plus `&$collected.append(...)` calls,
     supporting straight-line expressions, `if`/`else`, `match`, `for`, `let`/
     `var` bindings, and splicing `[T]` values.

## Decision

Adopt **Option 3**, delivered in two independent increments (Part A in M1,
Part B in M3 of [plan 0017](../plan/0017-desktop-ui-framework.md)).

### Part A: Expected-return-type generic inference (§20.4.1 amendment)

> **Superseded by [decision 0044](0044-expected-return-type-generic-inference.md)** (accepted in M1). See decision 0044 for the normative unified inference rules (including order-independent Pass 1 checking, `ArgumentInformation::none` extension, one-layer `Optional` look-through, and `type-mismatch` for concrete argument precedence).

### Part B: Trailing `@collect` blocks

#### 1. Declaration form (`specs/03-declarations.md` §3.2.8)

The **final** parameter of a top-level `func` (concrete or generic) or a
`method` (`borrowing`, `mutating`, or `consuming` on a concrete or generic
`struct`, `enum`, or `extension`) may be annotated `@collect` before its label
when:
- its declared type is the role-bound array type `[T]` (`Array<T>`, §20.12.5);
- its access effect is `borrowing` (default) or `consuming` (never `inout` or
  `initializing`);
- `T` is neither a linear type (§4.1.1) nor concrete `Void` (nor `Never`, §2.9).

```joyeer
public func View<A: Copyable>(
    styles: [Style] = [],
    @collect children: [Element<A>] = []
): Element<A>
```

Declaration boundaries:
- `@collect` is an unparenthesized parameter annotation (`param ::= [ '@collect' ] label [ identifier ] ':' [ access_effect ] type [ '=' expression ]`); `@collect(...)`, repeated `@collect`, or any other `@name` on a parameter is `parser.unsupported-syntax`.
- Disallowed on non-final parameters, non-`[T]` types, `inout`/`initializing` effects, linear `T`, concrete `Void` element types, `subscript` parameters, `@c_extern`/`@c_export` (§19.2), and root `main` (§3.2.6) (`type-checking.invalid-collect-parameter`).
- Disallowed on `protocol` requirements (`type-checking.invalid-protocol-member`, matching §20.2 and Decision 0045). A conforming witness may declare `@collect` on its final `[T]` parameter and still satisfies the requirement; `@collect` is ignored when called through a protocol constraint (§20.3).
- Disallowed on struct stored fields, enum associated values, and function types (§2.3.1). Explicit `init` (§3.7) support is deferred until explicit `init` itself is implemented.
- `@platform` variants (§11.5) must agree on `@collect` (`platform.signature-mismatch`).
- Compatible with Decision 0045 defaults: `@collect children: [Element<A>] = []` lets callers omit both `children:` and `{ ... }`, pass `children: xs`, or pass `{ ... }`.
- `@collect` does not change runtime ABI or function-value types (§5.6.1): callers may still pass the parameter explicitly by label (using `consume` when `consuming`), and calling a function value with a trailing block is `type-checking.unexpected-trailing-block`.

#### 2. Call-site trailing block syntax (`specs/appendix-c-grammar.md`, `specs/05-expressions.md` §5.6.2)

```ebnf
postfix_expr    ::= primary_expr postfix_op*
postfix_op      ::= '.' identifier
                 |  '?.' identifier
                 |  '(' [ call_arg , ... ] ')' [ trailing_block ]
                 |  trailing_block                  // only immediately after identifier or '.' identifier
                 |  '[' expression , ... ']'
                 |  '?'
                 |  '!'
trailing_block  ::= '{' statement* '}'              // same physical line as preceding ')' or identifier
```

- **Same-line attachment:** `{` must appear on the same physical line as the preceding `)` or `identifier` (matching `Parser::parsePostfixExpr()`'s `!startsLine` rule). Postfix chaining after `}` on the same line (e.g. `VStack { ... }.mapAction(...)`, `VStack { ... }?`, `VStack { ... }[0]`) works naturally; `f { ... } { ... }` never chains a second trailing block.
- **Control-flow header disambiguation:** Both bare `callee { ... }` and parenthesized `callee(...) { ... }` trailing blocks are disallowed at the top level of `if` conditions, `while` conditions, `for ... in` sources (including both range bounds `a..<b` / `a...b`), and `match` scrutinees (`allowTrailingBlock = false`). Nested delimiters (`(...)`, `[...]`, `{...}`) re-enable `allowTrailingBlock = true`, so `if check(view: View { a }) { ... }` and `for x in (buildList { a }) { ... }` work unambiguously.
- A trailing block is valid only when the callee's final parameter is marked `@collect` (other callees — including function values, enum cases, and protocol-constrained method calls — report `type-checking.unexpected-trailing-block`).
- Supplying both the labeled final argument and a trailing block is `type-checking.duplicate-collect-argument`.
- A trailing block takes no `consume` marker even when the `@collect` parameter is `consuming`.

#### 3. Exact type-checking, ownership, and desugaring rules

**Generic inference (§20.4.1):** A trailing `@collect` block carries no type of its own (`ArgumentInformation::none`, strength `0` in `==`/`!=` §20.13.2). Callee type parameters appearing in `[T]` must be determined by earlier arguments or the enclosing expected return type (Decision 0044) before checking the block; otherwise `type-checking.cannot-infer-type-parameter` is reported. If the substituted element type `T` at a trailing-block call site is concrete `Void`, the call is rejected (`type-checking.invalid-collect-parameter`).

**Evaluation order and exclusivity:** Receiver, earlier arguments, omitted defaults (Decision 0045), and the trailing block evaluate left to right in declaration order. If an earlier argument or default diverges/exits, the block does not execute. Exclusivity (§4.4) and `consume` commit (§4.7.1) treat the block identically to an explicit final argument.

**Desugaring:** Inside a `@collect` block targeting `[T]`, the compiler introduces a hidden local `var $items: [T] = []` in the caller's stack frame and checks statements recursively:

| Statement inside `@collect` block | Desugared semantics |
|---|---|
| Local `let` / `var` binding (`let x = ...`) | Executed normally; initializer is an ordinary value expression; contributes no elements. |
| Bare `if cond { ... } [else if ...] [else { ... }]` | Each branch is recursively checked as a `@collect` block appending to `$items`; `else` is optional and branches need not share a type. |
| Bare `match scrutinee { pat => ... }` | Checked for exhaustiveness as in §5.9; each arm body (block or single expression) is recursively checked as a `@collect` construct appending to `$items`. |
| `for x in seq { ... }` / `while cond { ... }` / nested `{ ... }` | Body is recursively checked as a `@collect` block appending to `$items`. |
| Any other expression statement `e` | Checked once with expected type: none for assignments; `[T]` for array literals when `T` is not `[U]`, and for generic calls (through `(...)`/`consume`/`?`) whose return type fails structural match against `T` but matches `[T]`; and `T` otherwise. Classified by resulting type `U`: (1) `Never` diverges; (2) assignable to `T` (incl. `Optional` wrap) appends one `T`; (3) exact `[T]` splices elements in order; (4) `Void` executes for side effects; (5) otherwise `type-checking.invalid-collect-element`. |

An `if` or `match` nested inside another expression (`let x = if ...`, `(if ...)`, call arguments) keeps ordinary value-expression semantics.

**Ownership of appended `T` and spliced `[T]` (§4.1.1, §4.3):**
- An owned temporary (`Widget(...)`, `makeWidgets()`, `[a, b]`) or explicit `consume place` moves (for `T`) or drains elements in order (for `[T]`) into `$items` — valid for both copyable and noncopyable `T` with zero element copies.
- An unmarked readable place (`w`, `content`) copies into `$items` when `T` is copyable, and reports `type-checking.copy-of-noncopyable` when `T` is noncopyable.

**Control-flow exits:** `return`, `?`, `break`, and `continue` target the enclosing function or nearest enclosing loop (§6.4, §6.5), deterministically destroying `$items` and earlier pending temporary arguments in reverse order. (Note for Phase 3 closures: unlike `@collect`, future non-escaping closures will bind `return` to the closure itself.)

At normal completion of the block, `$items` is passed as the `@collect` argument (borrowed if `borrowing` then destroyed after the call; moved if `consuming`).

## Consequences

- **Predictability & AI reliability**: one fixed desugaring table specifies the entire feature with zero hidden builder protocols, zero backtracking, and zero closure capture lifetimes.
- **Zero ARC / zero extra overhead**: the block runs inline in the caller's stack frame and builds a single `[T]` directly (empty `{}` produces inert-zero `[]` with zero allocations).
- **Composable custom components**: `func Card<A: Copyable>(title: String, @collect content: [Element<A>]): Element<A>` forwards `content` directly inside `View { ... }` (or `consuming [Element<A>]` with `consume content` for noncopyable `A`).
- **Diagnostics**:
  - New: `type-checking.invalid-collect-parameter`, `type-checking.unexpected-trailing-block`, `type-checking.duplicate-collect-argument`, `type-checking.invalid-collect-element`.
  - Reused: `parser.unsupported-syntax`, `platform.signature-mismatch`, `type-checking.invalid-protocol-member`, `type-checking.cannot-infer-type-parameter`, `type-checking.copy-of-noncopyable`, `semantic-analysis.overlapping-access`, `semantic-analysis.use-after-consume`, `semantic-analysis.linear-not-consumed`.

## Evidence

- Directly enables the declarative SwiftUI/React component syntax targeted by
  [plan 0017](../plan/0017-desktop-ui-framework.md) without introducing ARC or
  Swift's `@resultBuilder` complexity.
- Prior art: Kotlin's receiver-builder lambdas (narrowed here to a single
  compiler-checked array collector so Joyeer needs no implicit `this` receiver
  scoping) and Swift's collection/result builders (simplified to one fixed rule).
