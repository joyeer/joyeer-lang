# 0044: Expected-return-type inference for generic function calls

- Status: accepted (2026-12-04)
- Spec: amends [§20.4.1](../../specs/20-protocols.md#2041-inference-of-type-arguments),
  [§20.8](../../specs/20-protocols.md#208-diagnostics),
  [§20.12.1](../../specs/20-protocols.md#20121-construction), and
  [§20.13.2](../../specs/20-protocols.md#20132--and-)

## Context

[Plan 0017](../plan/0017-desktop-ui-framework.md) and general generic library
APIs (parsers, deserializers, typed builders, declarative UI constructors)
frequently define generic functions whose type parameter appears in the return
type and either does not appear in any argument or appears only behind
context-dependent arguments such as `.Case`, `nil`, `[]`, or nested generic
calls:

```joyeer
func Text<A>(value: String): Element<A>
func Button<A>(label: String, onClick: A): Element<A>
func View<A>(children: [Element<A>]): Element<A>

func view(): Element<CounterAction> {
    return View(children: [
        Text(value: "Count"),
        Button(label: "+", onClick: .Increment),
    ])
}
```

Today, [§20.12.1](../../specs/20-protocols.md#20121-construction) already infers
undetermined type arguments from an enclosing expected type when constructing a
generic `struct` or `enum` (`var b: Box<Double> = Box(value: 1)`,
`var m: Marker<Int> = Marker(count: 0)`), but
[§20.4.1](../../specs/20-protocols.md#2041-inference-of-type-arguments) forbids
return-type inference on generic function calls. Because Joyeer does not allow
explicit `<...>` type arguments at call sites (§20.4.1), a function such as
`Text<A>(value: String): Element<A>` or `empty<T>(): [T]` is currently
uncallable without passing a dummy witness argument.

This decision extracts and refines Part A of
[decision 0042](0042-trailing-collection-blocks.md) so expected-return-type
inference can be adopted independently in Phase 1 (M1) while `@collect` trailing
blocks remain scheduled for Phase 3 (M3).

Constraints from [the preamble](../../specs/00-preamble.md):
- **Predictable, local inference** — no Hindley-Milner / Swift-style
  bidirectional constraint solver with exponential backtracking.
- **No explicit call-site `<...>` syntax** — preserve the unambiguous grammar of
  §20.4.1.
- **Soundness with `Optional` wrapping and protocol constraints** — expected
  types must not override concrete argument types when an argument already
  determines a type parameter (e.g. `let y: Int? = show(x: n)` where `n: Int`
  and `Int` satisfies `Printable` while `Int?` does not).

## Options considered

1. **Require phantom/witness arguments (`Text(value: "Count", actionType: ...)`).**
   - Rejected: noisy for every generic constructor function, hostile to AI
     authoring and human review, and inconsistent with generic struct
     initializers which already use expected types.
2. **Allow explicit `<...>` call-site type arguments (`Text<CounterAction>(...)`).**
   - Rejected: reintroduces `<` vs comparison parsing ambiguity (§20.4.1) and
     forces callers to repeat types already written in the enclosing signature.
3. **Full bidirectional constraint solver.**
   - Rejected: high implementation and diagnostic complexity; conflicts with
     Joyeer's goal of simple, predictable rules.
4. **Structural unification of the declared return type against the enclosing
   expected type, harmonized with §20.12.1 (this decision).**
   - Uses the exact same one-pass structural unification already in §20.4.1 and
     §20.12.1, plus forwarding expected-type hints into arguments whose own
     subexpressions need context (such as `[Text(...), Button(..., onClick: .Inc)]`).

## Decision

Extend [§20.4.1](../../specs/20-protocols.md#2041-inference-of-type-arguments)
so generic function calls and generic type constructions share one unified,
order-independent inference rule. This supersedes the earlier
`conflicting-type-argument` wording for argument-vs-expected disagreement in
§20.12.1 and [decision 0042](0042-trailing-collection-blocks.md) Part A, as
well as §20.12.1's blanket rule that a parameter of a generic callee provides
no expected type.

1. **Sources of an expected result type `E`.**
   An expected type exists wherever the enclosing construct supplies one:
   - a `let` or `var` binding annotation (`let x: E = ...`);
   - a `return` expression, or the trailing expression of a function body whose
     declared return type is neither `Void` nor `Never` (discarded trailing
     expressions in `Void`/`Never` bodies receive no expected type, so
     `func f() { makeAny() }` does not silently infer `Void`);
   - an assignment target or struct field initializer of known type;
   - an array literal element, dictionary key/value, enum payload, or call
     argument whose substituted target type contains no undetermined type
     parameters of the enclosing callee (it may mention the enclosing generic
     function's own type parameters);
   - an `if` / `match` branch or block trailing expression when the enclosing
     construct has an expected type;
   - the operand of postfix `?` when the `?` expression has an expected type `E`
     inside a `Result<_, Err>`- or `Optional<_>`-returning function (supplying
     `Result<E, Err>` or `Optional<E>`), and transparent wrappers (`(e)`,
     `consume e`, `&e`);
   - the weaker operand of `==` / `!=` when the other operand has a type of its
     own (§20.13.2).

2. **Computing expected-type bindings from `R` and `E`.**
   Given the callee's declared return type `R` and an enclosing expected type
   `E` (ignoring `Error` and `Any` at any binding position):
   - Structurally unify `R` against `E` (matching type constructors, generic
     arguments, and function-type parameter/return types and access effects).
     Bound types may be concrete types or type parameters of the enclosing
     generic function. Partial structural matches (e.g. `Pair<T, Int>` against
     `Pair<String, Bool>`) still bind `T = String` so the enclosing site
     reports a clean `type-mismatch`.
   - **One-layer `Optional` look-through**: if `R` is neither a bare type
     parameter of the callee nor an instance of the `optional` role enum, and
     direct structural unification of `R` against `E` fails at the top level
     while `E` is an instance of the `optional` role `Optional<U>`, structurally
     unify `R` against `U` instead. Double optionals do not look through twice:
     `let xs: Optional<[Int]?> = makeList()` fails `cannot-infer-type-parameter`,
     while `let xs: [Int]? = makeList()` and `let b: Box<Int>? = Box(value: 1)`
     succeed, `let opt: Int? = makeAny()` binds `T = Int?`, and
     `let opt: Optional<Int?> = makeOpt()` binds `T = Int?`.
   - Record `expectedBindings` and any internal conflict where one type
     parameter of the callee unifies with two different types in `E` (e.g.
     `func dup<T>(): Pair<T, T>` with expected `Pair<Int, String>`).

3. **Three-step inference order (order-independent, no backtracking).**
   - **Arguments carrying no type of their own (`ArgumentInformation::none`)**
     — skipped during Passes 1–3 and checked against the substituted signature
     afterward: `nil`, `[]`, `[:]`, `.Case(...)`, payloadless generic enum
     cases (`Tree.Leaf`), calls to a generic function/initializer/case whose
     return type mentions a type parameter not covered by any non-`none`
     argument (e.g. `Text(value: "Count")`, `Button(label: "+", onClick: .Increment)`,
     `Padding(amount: 16, child: Text(...))`), array literals whose first
     element carries no type of its own, dictionary literals whose first
     entry's key or value carries no type of its own, `if`/`match` expressions
     with any branch/arm carrying no type of its own, and transparent wrappers
     (`(...)`, `consume`, `&`, `expr?`, block trailing expression).
   - **Pass 1 (non-literal arguments with a type of their own):** Check each
     such argument with **no** expected type and structurally unify its
     parameter type `P` with its actual type (ignoring `Never`). Because Pass 1
     passes no expected hints, inference is 100% argument-order-independent and
     never retypes non-literal expressions like `1 + 2`. Concrete arguments
     always win over `expectedBindings`: `let y: Int? = show(x: n)` binds
     `T = Int` and wraps the result to `Int?`; `var a: Box<Int> = Box(value: s)`
     binds `T = String` and reports `type-mismatch` at the binding;
     `let p: Pair<Int, String> = dup(a: n, b: n)` binds `T = Int` and reports
     `type-mismatch` at the binding.
   - **Pass 2 (bind remaining open parameters from expected return type):**
     For every callee type parameter still unbound after Pass 1:
     - If `expectedBindings` recorded an internal conflict for that parameter,
       report `type-checking.conflicting-type-argument`.
     - Otherwise, if `expectedBindings` bound that parameter, commit that
       binding and mark it as bound from the expected type.
   - **Pass 3 (literal arguments):** Check each literal argument against its
     substituted parameter type whenever every callee type parameter occurring
     in `P` is bound (and non-conflicted) in `inference.bindings` — checking
     membership in `inference.bindings` rather than `!mentionsAny(substituted)`
     so self-recursive generic calls where caller and callee share type
     parameter `SymbolId`s work cleanly. Unify any still-open parameter with
     the literal's default type (`Int`, `Double`, etc.). When a literal's
     parameter type was fixed by the expected type, ordinary assignability
     applies (`var a: Box<Int?> = Box(value: 1)`).
     - *Note on bare `R = T` with `Optional` expected type and literals:*
       In `let y: Int? = show(x: 1)` or `let y: String? = show(x: "hi")`,
       Pass 2 binds `T = Int?` / `String?` before Pass 3 sees the literal; if
       `T` has a protocol constraint that `Optional` does not satisfy, wrap
       explicitly as `.Some(show(x: 1))` (and `unsatisfied-constraint` suggests
       `.Some(...)` when `T` was bound from an `Optional` expected type).
   - **Final check:** Any type parameter still unbound after Pass 3 reports
     `type-checking.cannot-infer-type-parameter`. Constraint checking
     (§20.4.2), `Never`/`linear` rejection (§20.4.1, §20.12.3), and ordinary
     argument checking (now supplying substituted expected types to all
     arguments skipped as carrying no type of their own) proceed unchanged.

4. **`==` / `!=` symmetry (§20.13.2) and boundaries.**
   - In `==` / `!=`, a generic function call that carries no type of its own
     (the exact predicate in §3 above) has operand strength `0`, matching
     `Box(value: 1)` and `Tree.Leaf`. Thus `empty() == xs` and `xs == empty()`
     both succeed symmetrically, `id(x: small) == 1` (`small: UInt8`) keeps
     strength `3` and still succeeds, and `empty() == empty()` / `empty() == nil`
     report `cannot-infer-type-parameter` / `missing-contextual-type`.
   - Return-type inference does **not** run when no enclosing expected type
     exists (`let x = makeEmpty()` remains `type-checking.cannot-infer-type-parameter`).
   - Generic function values remain disallowed (§20.4.1).

## Review

Reviewed by `language-designer` on 2026-12-04; all blockers (B1–B5) and
suggestions (S1–S5) resolved:
- **B1**: Chose Option A (keep Pass 1 strictly hint-free and order-independent;
  extend `ArgumentInformation::none` to open generic calls, containers, and
  branches).
- **B2**: Replaced "concrete type" wording with types free of the callee's own
  undetermined parameters and fixed self-recursive `SymbolId` readiness check.
- **B3**: Excluded conflicted `expectedBindings` entries and clarified Pass 1
  concrete-argument precedence vs Pass 2 internal return conflict.
- **B4**: Gave open generic function calls strength `0` in `==` / `!=` while
  keeping determined generic calls at strength `3`.
- **B5**: Explicitly noted superseding §20.12.1 and 0042 Part A, and fixed
  `Int??` example to `Optional<Int?>`.
- **S1–S5**: Documented bare-`T` + `Optional` + literal trade-off and `.Some`
  hint, completed §1 expected-type sources (`?`, transparent wrappers, guarded
  `Void`/`Never` trailing expressions), clarified `Optional` look-through edge
  cases and `Never`/`linear` checks, and updated §20.8 diagnostic table.

## Consequences

- **Easier**: Pure-function generic constructors (`Text<A>`, `Button<A>`,
  `View<A>`, `empty<T>()`, `decode<T>(bytes:)`) work seamlessly without
  explicit type arguments or phantom parameters, and nested generic trees
  propagate expected types top-down in one pass.
- **Unified**: §20.4.1 and §20.12.1 follow a single consistent inference rule
  instead of treating struct initializers as a special case.
- **Diagnostics**:
  - `type-checking.cannot-infer-type-parameter` help text is updated so it no
    longer claims that the result type never informs inference; instead it
    suggests passing an argument or providing an expected type (e.g. a binding
    annotation).
  - `type-checking.conflicting-type-argument` covers both argument-vs-argument
    conflicts and internal return-type conflicts (e.g. `Pair<T, T>` vs
    `Pair<Int, String>`).
- **Testing**: Unit and E2E tests must cover return-only inference, contextual
  `.Case` / literal resolution after return-type inference, nested generic calls
  inside array/call arguments, one-layer `Optional` look-through (and non-look-through
  for bare `T` and `Optional<T>`), concrete argument precedence over expected
  type (`let y: Int? = show(x: n)`), internal return-type conflicts, and missing
  expected type errors.

## Evidence

- Matches Joyeer's existing §20.12.1 generic construction rule and extends it
  cleanly to generic functions.
- Directly unblocks pure-Joyeer UI constructors and layout helpers in
  [plan 0017](../plan/0017-desktop-ui-framework.md) without introducing a
  constraint solver or `<...>` call-site syntax.
