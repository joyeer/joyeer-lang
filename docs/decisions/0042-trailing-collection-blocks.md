# 0042: Trailing collection blocks (`@collect`) and expected-type generic inference

- Status: proposed (2026-12-03)
- Spec: amends [§20.4.1](../../specs/20-protocols.md#2041-inference-of-type-arguments),
  [§5.6](../../specs/05-expressions.md), and
  [Appendix A](../../specs/appendix-a-reserved.md) once accepted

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

When type-checking a call to a generic function `f<T1, ...>(...): R`:

1. Unify non-literal arguments against parameter types as today (§20.4.1).
2. If any type parameter remains undetermined **and** the call has an enclosing
   expected type `E` (from a `let`/`var` annotation, `return` type, enclosing
   call parameter, array element type, or `@collect` element type), structurally
   unify `R` against `E` to determine remaining type parameters.
3. If unification of arguments and `E` disagrees on any type parameter, report
   `type-checking.conflicting-type-argument`.
4. Then check literal and contextual-member arguments (such as `.Increment`)
   against the substituted parameter types, exactly as today.

This aligns generic function calls with generic struct/enum construction
(§20.12.1) without adding bidirectional constraint-solver backtracking.

### Part B: Trailing `@collect` blocks

#### 1. Declaration form

A function's **final** parameter may be annotated `@collect` when its type is
`[T]` (for any concrete or generic element type `T`) and its access effect is
`borrowing` or `consuming`:

```joyeer
public func View<A>(
    styles: [Style] = [],
    @collect children: [Element<A>]
): Element<A>
```

Rules on declarations:
- `@collect` is permitted only on the last parameter of a function or method.
- The parameter's type must be the role-bound array type `[T]`.
- `@collect` does not change the runtime ABI or signature of `View`: callers may
  still pass the parameter explicitly by label (`View(styles: [...], children: [...])`).

#### 2. Call-site trailing block syntax

```
call_expr       ::= postfix_expr '(' [ call_arg , ... ] ')' [ trailing_block ]
                 |  postfix_expr trailing_block
trailing_block  ::= '{' statement* '}'
```

- A trailing block is valid only when the callee's final parameter is marked
  `@collect` (or, once Phase 3 closures land, when the final parameter is a
  non-escaping closure; both forms cannot be ambiguous because `@collect`
  applies only to `[T]`, never a function type).
- The caller must not supply both a labeled `children:` argument and a trailing
  block (`type-checking.duplicate-argument`).
- A trailing block is parsed only on the same line as the closing `)` or
  callee identifier (or after an explicit call), preventing ambiguity with
  `if cond { ... }` and `match scrutinee { ... }` where the condition/scrutinee
  already precedes a block.

#### 3. Exact desugaring rules

Inside a `@collect` block targeting `[T]`, the compiler introduces a hidden
mutable local `var $items: [T] = []` in the caller's scope (zero heap
allocation for closures, zero ARC; outer locals are accessed under ordinary
Joyeer borrowing and exclusivity rules) and transforms statements recursively:

| Statement inside `@collect` block | Desugared semantics |
|---|---|
| Local `let` / `var` binding or assignment (`let x = ...`) | Executed normally; contributes no elements. |
| Expression of type `T` | `&$items.append(element: expr)` (with expected type `T` propagated into `expr`, enabling Part A inference and `.Case` syntax). |
| Expression of type `[T]` (splice, e.g. forwarding a `content: [Element<A>]` parameter) | Appends every element of the array in order into `$items`. |
| Expression of type `Void` (e.g. `assert(...)`, `print(...)`) | Executed normally; contributes no elements. |
| `if cond { ... } [else if ...] [else { ... }]` | Each branch is recursively checked as a `@collect` block appending to `$items`; `else` is optional. |
| `match scrutinee { pat => ... }` | Each arm body is recursively checked as a `@collect` block (or single `T` / `[T]` expression) appending to `$items`. |
| `for x in seq { ... }` / `while cond { ... }` | Loop body is recursively checked as a `@collect` block appending to `$items`. |
| Any other expression type `U` (`U != T`, `U != [T]`, `U != Void`) | Compile-time error `type-checking.invalid-collect-element` naming expected `T` (or `[T]`) and actual `U`. |

Control-flow exits (`return`, `break`, `continue`, postfix `?`) inside a
`@collect` block behave identically to ordinary statements in the enclosing
function (because the block runs inline in the caller, not in an escaping
closure), with `$items` deterministically destroyed on early exit.

At the end of the block, `$items` is passed as the `@collect` argument to the
callee (moved if `consuming`, borrowed if `borrowing`).

## Consequences

- **Predictability & AI reliability**: one 8-row table specifies the entire
  feature. There are no hidden builder protocols, no overload resolution
  cascades, and no closure capture lifetimes to debug.
- **Zero ARC / zero extra overhead**: the block runs inline in the caller's
  stack frame and builds a single `[T]` directly.
- **Composable custom components**: a pure-function component such as
  `func Card<A>(title: String, @collect content: [Element<A>]): Element<A>`
  forwards `content` by simply writing `content` on a line inside its own
  `View { ... }` block (spliced as `[Element<A>]`).
- **Diagnostics required**:
  - `type-checking.invalid-collect-parameter` (non-final parameter or non-`[T]`
    type).
  - `type-checking.unexpected-trailing-block` (callee's final parameter does
    not accept a trailing block).
  - `type-checking.invalid-collect-element` (expression in block has type
    other than `T`, `[T]`, or `Void`).
- **Interaction with future non-escaping closures**: when Plan 0014 Phase 3 adds
  non-escaping closures, trailing `{ x in ... }` syntax extends naturally to
  final closure parameters without conflicting with `@collect [T]`.

## Evidence

- Directly enables the declarative SwiftUI/React component syntax targeted by
  [plan 0017](../plan/0017-desktop-ui-framework.md) without introducing ARC or
  Swift's `@resultBuilder` complexity.
- Prior art: Kotlin's receiver-builder lambdas (narrowed here to a single
  compiler-checked array collector so Joyeer needs no implicit `this` receiver
  scoping) and Swift's collection/result builders (simplified to one fixed rule).
