# 0045: Function parameter default values

- Status: accepted (2026-12-04)
- Spec: amends [§3.2.5](../../specs/03-declarations.md#325-default-parameter-values),
  [§5.6](../../specs/05-expressions.md#56-function-calls), and
  [§20.4.1](../../specs/20-protocols.md#2041-inference-of-type-arguments)
- Builds on: [decision 0044](0044-expected-return-type-generic-inference.md) (generic
  return-type inference when omitted defaults leave type parameters open)

## Context

[§3.2](../../specs/03-declarations.md#32-functions) already reserves
`= expression` on function parameters, and synthesized struct initializers
already support default field values (`struct S { var x: Int = 0 }`), letting
callers omit defaulted fields while keeping remaining labeled arguments in
declaration order.

However, functions, methods, and explicit initializers do not yet implement
default parameter values. In the desktop UI framework
([plan 0017](../plan/0017-desktop-ui-framework.md)) and general library APIs,
constructors and helpers such as `FlexStyle`, `Text`, `View`, `pushQuad`, and
`measureText` have optional configuration parameters (alignment, clip rect,
font weight, DPI scale, gap, padding). Without parameter defaults, callers must
either write verbose boilerplate or maintain awkward parallel helper functions
(`makeSimple` vs `makeWithOptions`), violating Joyeer's "one obvious way"
principle ([§0.1](../../specs/00-preamble.md)) since Joyeer deliberately has
no function overloading (§12.2).

Constraints from Joyeer's design:
- **Mandatory call-site labels** (§3.2.1): every supplied argument carries its
  label and appears in parameter declaration order.
- **No overloading** (§12.2): defaults replace arity-based overloads cleanly.
- **Value semantics & deterministic destruction** (§4): default expressions
  must evaluate freshly per call (never shared mutable singletons) and obey
  ordinary ownership, exclusivity, and noncopyable / linear rules.
- **Predictable type checking** (§20.4.1): omitted defaults must not introduce
  constraint backtracking in generic inference.

## Options considered

1. **Trailing-only default parameters.**
   - Only parameters at the end of a parameter list may have defaults.
   - Rejected: Joyeer already requires labels on every argument and already
     allows omitting any defaulted struct field in any position while keeping
     supplied arguments in declaration order. Allowing defaults in any position
     is strictly more useful for configuration-heavy APIs and keeps functions
     consistent with struct initializers.
2. **Compile-time constant defaults only.**
   - Restrict default expressions to constant literals.
   - Rejected: cannot express common defaults like `styles: [Style] = []`,
     `clip: Rect = unclippedRect()`, or `edges: Edges = zeroEdges()`, which
     are the primary motivation for UI and library APIs.
3. **General per-call default expressions evaluated in parameter declaration
   order, with callee-scope resolution and strict restrictions on access
   effects and declarations (this decision).**
   - Matches Joyeer's existing struct field default model, works with
     non-constant and noncopyable expressions, and stays simple for both
     compiler and reviewers.

## Decision

### 1. Declaration syntax and allowed positions

```
param ::= label [ identifier ] ':' [ access_effect ] type [ '=' expression ]
```

- Any parameter of a top-level `func`, a `method` (inside a concrete or generic
  `struct`, `enum`, or `extension`), or an explicit `init` (once explicit
  `init` is implemented, §3.7.1) may carry a default expression `= expr`, in
  any position (not restricted to trailing parameters).
- **Access effects**: a default value is permitted only on `borrowing` (default)
  and `consuming` parameters. Writing a default on an `inout` or `initializing`
  parameter is `type-checking.invalid-default-parameter`, because those effects
  require a caller-owned storage place. A `borrowing` parameter of `linear` type
  (§4.1.1) may never declare a default (`type-checking.invalid-default-parameter`),
  even if the default expression has type `Never`.
- **Disallowed declarations**:
  - `@c_extern` and `@c_export` declarations (`type-checking.invalid-default-parameter`,
    matching §19.2): C ABI signatures cannot omit arguments.
  - `protocol` requirement declarations (`type-checking.invalid-protocol-member`,
    matching §20.2 & §20.8). A conforming witness may declare defaults, which
    are ignored when invoked through a generic protocol constraint (§20.3).
  - `subscript` parameters (`type-checking.invalid-default-parameter`):
    subscripts are positional (§5.5).
  - Function types (`(Int): Int`, §2.3.1) do not carry default values. Naming a
    function with defaulted parameters as a function value (§5.6.1) produces a
    function value of its **full arity** (all parameters required when called
    positionally through the function value).
  - Root `main` entry point (`type-checking.invalid-default-parameter`); a
    dependency module's `main` is an ordinary function (§3.2.6).

### 2. Scope, effective visibility, checking, and cycle detection

- **Lexical resolution vs. evaluation timing** (amending §3.2.5): a default
  expression is **lexically resolved** in the enclosing file or type-member
  scope of the declaring callable (with enclosing generic type parameters and
  the `Self` type alias in scope, §3.9), **not** in the function's parameter
  scope and **not** in the caller's scope. It is **evaluated** at each call
  site where the argument is omitted, once per call.
  - A default expression **cannot** reference `self` (receiver value) or any
    parameter of the same callable. Referencing an unqualified identifier that
    matches any external label or internal name of a parameter of the same
    callable reports `name-resolution.parameter-in-default-expression` (so a
    top-level constant with the same name is never silently captured).
  - A default expression **cannot** use `return`, `break`, `continue`, or
    postfix `?`.
- **Declaration-site checking**: every default expression is type-checked and
  semantically analyzed **once** at the declaration site — even if no call omits
  the parameter — with the parameter's declared type as its expected type
  (enabling `= []`, `= nil`, `= .Auto`, `= 0.0`, etc., and without a `consume`
  marker on `consuming` parameters: write `x: consuming String = makeStr()`,
  never `= consume makeStr()`).
  - For a generic function or generic-type method, the default expression is
    checked once against the uninstantiated parameter type (§20.6) and
    instantiated with the inferred type arguments when omitted (amending
    §20.4.1). Generic calls/constructions inside default expressions add edges
    to §20.6's expanding-generic-recursion graph.
- **Effective-accessibility rule**: every symbol referenced in a default
  expression must be at least as accessible as the callable's effective
  visibility (§12.2: `func.visibility` for free functions;
  `min(enclosingType.visibility, member.visibility)` for methods and `init`;
  `synthesizedInit.visibility` for struct field defaults). In addition, a
  `public` default expression may not directly call `@c_extern` bindings or
  `joyeer_intrinsic_*` layout intrinsics (§19.1, §20.12.5). Violations report
  `type-checking.inaccessible-default-expression`.
- **Cycle rejection**: build a directed edge `(F, p) -> (G, q)` whenever the
  default expression of parameter `p` of `F` contains a call to `G` that omits
  defaulted parameter `q` (covering functions, methods, `init`, and synthesized
  struct initializers). Any cycle is rejected at compile time with
  `type-checking.cyclic-default-parameter`. Non-cyclic recursive calls that
  explicitly supply the parameter (`func f(depth: Int, x: Int = f(depth: 0, x: 1))`)
  remain valid.
- **Noncopyable, linear, and `Never` defaults**:
  - A default expression has the same ownership and temporary lifetime as an
    explicit temporary argument at the call site (§4.7).
  - A `consuming` parameter of `linear` type may declare a default; if omitted,
    semantic analysis treats it as a pending linear temporary during evaluation
    of subsequent arguments so an early exit (`?`, `return`) in a later supplied
    argument is rejected with `semantic-analysis.linear-not-consumed` (§4.7.1).
  - A `Never`-typed default expression (e.g. `= fatalError(message: "...")`) is
    permitted wherever defaults are allowed (except `borrowing` linear); when
    omitted, evaluation diverges at that parameter's declaration-order slot and
    subsequent arguments/defaults and the call are unreachable.

### 3. Call-site matching and evaluation order

- **Matching**: callers write labeled arguments in parameter declaration order
  (§3.2.1), omitting any subset of parameters that have default values.
  - Omitting a parameter without a default is `name-resolution.argument-count-mismatch`
    (with the range `expects N to M argument(s)`).
  - Out-of-order labels remain `name-resolution.argument-out-of-order`;
    duplicate labels remain `name-resolution.unexpected-argument-label`.
- **Evaluation order**: receiver (if any), caller-supplied arguments, and
  omitted default expressions are evaluated **in interleaved parameter
  declaration order**, left to right, freshly on every call (synthesized struct
  initializers are aligned to the same interleaved declaration order).
  - If an earlier argument or default diverges (`Never`), subsequent arguments
    and defaults are not evaluated.
- **Generic calls (§20.4.1)**: an omitted parameter with a default value
  determines **no** type parameters. After type arguments are inferred from
  supplied arguments and any expected return type (Decision 0044), omitted
  defaults are instantiated with the inferred substitution.

## Review

Reviewed by `language-designer` on 2026-12-04; all blockers (B1–B8) and
suggestions (S1–S4) resolved:
- **B1**: Explicitly amended §3.2.5 to separate callee-scope lexical resolution
  from call-site evaluation timing.
- **B2**: Disallowed defaults on both `@c_extern` and `@c_export` (§19.2).
- **B3**: Adopted the Effective-Accessibility Rule (plus `@c_extern`/intrinsic
  gate on `public` defaults).
- **B4**: Kept `type-checking.invalid-protocol-member` for protocol requirement
  defaults (§20.2 / §20.8) and cited §20.3 for witness calls.
- **B5**: Amended §20.4.1 for check-once + instantiate-on-omit generic defaults
  and expanding-generic-recursion edges.
- **B6**: Added compile-time cycle rejection (`type-checking.cyclic-default-parameter`).
- **B7**: Added `init`, disallowed `subscript`, covered generic `struct`/`enum`
  methods (`Self` and `T` in scope, `self` not), and fixed grammar typos.
- **B8**: Added declaration-site semantic analysis, `borrowing` linear
  rejection, `consuming` linear pending-temporary rule, no-`consume` syntax
  note, and `Never` default semantics.
- **S1–S4**: Aligned struct construction evaluation order/visibility/cycles,
  added `name-resolution.parameter-in-default-expression` anti-shadowing check,
  delegated temporary lifetime to §4.7, and adopted §3.2.5 spec wording.

## Consequences

- **Easier**: UI and standard library APIs (`FlexStyle`, `Text`, `View`,
  `measureLine`, etc.) offer clean optional parameters with mandatory labels
  and zero overloading.
- **Consistent**: functions and methods match synthesized struct initializers'
  existing omit-in-declaration-order behavior.
- **Diagnostics**:
  - `type-checking.invalid-default-parameter`: default on `inout`/`initializing`
    parameter, `@c_extern`, protocol requirement, or `main`.
  - Control-flow / `self` / parameter-reference rejections inside default
    expressions (existing `return`/`break`/`continue`/`?` outside function body
    diagnostics + unresolved identifier when referencing parameters).
- **Testing**: parser, name resolution, type checking (invalid access effects,
  `@c_extern`, protocol requirements, generic substitution, function values),
  semantic analysis, and E2E (`-O0`..`-O3`) tests for evaluation order,
  per-call fresh evaluation, cross-module defaults, generic defaults, and
  noncopyable/heap-owning defaults with zero leaks.

## Evidence

- [§3.2](../../specs/03-declarations.md#32-functions) and
  [§20.4.1](../../specs/20-protocols.md#2041-inference-of-type-arguments)
  already anticipate parameter default values in the grammar and generic
  inference rules.
- `validateCallArguments` in `compiler/frontend/nameresolution.cpp` already
  implements per-parameter `required` flags and range diagnostics for struct
  field defaults.
