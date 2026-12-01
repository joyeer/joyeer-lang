# 0039: Non-escaping views: `StringView` and `Span<T>`

- Status: proposed (2026-11-30), revised after a language-designer review (see "Review")
- Spec: none yet. Adoption amends, besides a new §4.11 "Views":
  - [§2.1.1](../../specs/02-types.md#211-string-is-byte-indexed), [§2.3.1](../../specs/02-types.md#231-function-types)
    (a result "may be any type") and [§2.6](../../specs/02-types.md#26-generics);
  - [§3.2.2](../../specs/03-declarations.md#322-return-type) and [§3.6](../../specs/03-declarations.md#36-subscript-declarations);
  - [§4.1](../../specs/04-memory.md#41-value-semantics-is-the-only-semantics) ("neither of which is a first-class
    value"), [§4.1.2](../../specs/04-memory.md#412-ownership-state-vs-access-effect-two-axes) (binding table),
    [§4.4](../../specs/04-memory.md#44-the-law-of-exclusivity) (a borrow longer than one statement),
    [§4.5.3](../../specs/04-memory.md#453-lexical-lifetime-of-projections), [§4.8](../../specs/04-memory.md#48-no-reference-types)
    and [§4.10.3](../../specs/04-memory.md#4103-no-reference-or-projection-may-be-returned), which today says a
    result is always owned;
  - [§6.3](../../specs/06-statements.md#63-for-in), [§7](../../specs/07-patterns.md) (string-literal patterns);
  - [§20.3](../../specs/20-protocols.md#203-conformance), [§20.4.1](../../specs/20-protocols.md#2041-inference-of-type-arguments),
    [§20.12.5](../../specs/20-protocols.md#20125-layout-intrinsics-toolchain-authorized-units-only) and
    [§20.13.2](../../specs/20-protocols.md#20132--and-);
  - [§21](../../specs/21-concurrency.md) and [Appendix C](../../specs/appendix-c-grammar.md).
- Builds on [0015](0015-noncopyable-and-linear-types.md) (the "possibly live" analysis),
  [0022](0022-generic-types-and-layout-intrinsics.md) (generic library structs),
  [0025](0025-library-collection-capabilities.md) and [0026](0026-library-array.md) (role-bound
  collections and element addressors), and [0031](0031-equatable.md) (`Equatable`).

## Context

Joyeer has no way to look at part of a value without copying it. §2.1.1 says so directly: a
zero-copy byte view "would require a scoped non-escaping projection type", and the
[string notes](../impl/string.md#remaining-work) list one as remaining work. The cost shows up in
every program that handles text or buffers:

- **Substrings copy.** `Foundation.substring(text:start:end:)` allocates a new `String`. The
  repository's own Joyeer code calls it 69 times across 12 files (`fern`, `System.path`, the
  web-server example). Each call is an allocation plus a byte copy, often of a range that is only
  compared and then dropped.
- **Iteration copies.** §6.3: "Iterating a variable copies it first." `for b in text` over a
  64 KiB manifest clones 64 KiB before reading the first byte. The documented workaround is a
  `while` loop with an index.
- **Helpers take `(text, start, end)` triples.** Without a view, code passes a whole string plus
  integer bounds. The web server re-implements `findByte`, `indexOfByte`, `startsWith` and
  `endsWith` over such triples in each file, and every one repeats its own bounds logic. That is
  the kind of code an AI regenerates slightly differently each time and a reviewer has to check
  each time.
- **No sub-buffer parameters.** A function cannot accept "these 4096 bytes of that array" for
  reading. It takes the whole array plus offsets, or a copy.

C and Rust programs depend on this operation: `&str` and `&[T]` in Rust, `(ptr, len)` in C. A
language meant to replace them needs a zero-copy, bounds-checked equivalent.

The constraints are the project's own:

- **No reference types** that can be stored (§4.8), and no lifetime annotations a reviewer must
  solve.
- **Value semantics and deterministic destruction** (§4): a view must never outlive or alias a
  mutation of its source.
- **Explicit intent** (§0.1 principle 2): copies and ownership transfers stay visible.
- **AI authoring reliability:** the rules must be learnable from one page, and every rejection must
  name the source, the view and the fix.
- **Zero-cost** (§0.1.2): a view is a pointer and a count, with no allocation, destruction or
  reference count.

## What is needed

1. Read-only views of `String` bytes and `Array<T>` elements that cost two words and no allocation.
2. Views as local bindings that live across statements, not only within one statement as §4.5.3
   projections do.
3. Views as parameters and as results of functions that derive them from their parameters (`trim`,
   `find`, and a field cursor in place of `split`, which would need an array of views).
4. A static guarantee, with no runtime tracking, that while a view is live its source is neither
   mutated, moved, reassigned nor destroyed.
5. An explicit, visible way to turn a view back into an owned value.

## Options considered

1. **Status quo: owned copies plus index triples.** No language change. Every substring allocates,
   every iteration of a variable copies, and helper APIs keep their `(text, start, end)` shape.
   This fails the zero-cost goal on the most common text-processing paths. Rejected.
2. **Reference-counted or copy-on-write substrings.** `Substring` shares its source's buffer
   through a count. §0.1 principle 3 and §4.1 rule out reference counting. It also hides the cost
   of keeping a large buffer alive through a small slice. Rejected.
3. **First-class references with lifetime parameters (Rust).** `&'a str` and `&'a [T]` as ordinary
   types that can be stored in fields, containers and generic parameters. This is fully expressive,
   but it reverses §4.8 and adds lifetime parameters, variance and elision rules that are the
   largest source of compile errors that AI-written Rust has to repair. Rejected for this design;
   phase 2 adds the most important part (views inside structs) without lifetime parameters.
4. **Second-class views with dependency tracking (this proposal).** Views are values of a small set
   of *non-escapable* types. A view's dependencies are tracked by the compiler, not written as
   lifetimes. They can be locals, parameters and, with a `dependsOn` clause, results. They cannot be
   stored in places that outlive the function or be sent to another task. Prior art: Swift's
   `~Escapable` types, `Span` and lifetime dependencies (SE-0446, SE-0447), and Hylo's projections.
   This keeps §4.8's guarantee that no storable value aliases another, and extends §4.5's
   projections from one statement to one block.
5. **Views that end at last use (non-lexical).** Like option 4, but a view's borrow ends at its last
   use instead of at the end of its block. This accepts more programs, but it makes the end of a
   borrow depend on where the last read happens to be, which §4.5.3 deliberately avoided. Rejected
   in favor of block-scoped ending plus an explicit early end (`consume v`, rule 6).

## Decision

Option 4, delivered in phases. Phase 1 is the rule set below.

### 1. The view types

The collections prelude declares two library structs, bound by new closed roles in the manner of
`array_type` (0025):

| Type | Role | Views | Element access |
|---|---|---|---|
| `StringView` | `string_view` | the bytes of a `String`, or a string literal | `v[i]: UInt8`, read-only |
| `Span<T>` | `span_type` | a contiguous range of `Array<T>` elements | `s[i]`, a borrowing projection of the element |

Both are represented as `{ data: Int, count: Int }` (two words, the same shape as `String`). They
have no `deinit`, need no destruction, and are trivially copyable. A copy is another view of the
same bytes or elements, with the same dependencies. `v.bytes()` gives the `Span<UInt8>` of a
`StringView`, with the same dependencies.

The `span_type` role is closed like the other collection roles (§20.12.5): a `Span<T>` owns no `T`,
is copyable whatever `T` is, never needs destruction, and accepts any `T`, including a noncopyable
or linear one. It is the one role-bound generic struct that takes a linear type argument without the
must-transfer rules, because nothing in it can move, copy or drop a `T`; borrowing elements is all
it does. That exception is part of the role and is not available to user declarations
(§20.12.3 is unchanged for them).

`MutableSpan<T>` (exclusive, element-writable) is deferred to phase 3.

### 2. Non-escapable types and where they may appear

A type is **non-escapable** when it is `StringView` or `Span<T>`, or an `Optional` or `Result`
whose payload or error type is non-escapable. The `Optional`/`Result` exception follows the one
those role-bound enums already have for linearity (§4.1.1). Phase 2 adds structs and enums with
non-escapable fields.

A non-escapable value may appear only where its lifetime is bounded by the current function:

| Position | Phase 1 |
|---|---|
| `let` / `var` local binding | yes |
| `borrowing` parameter | yes |
| `inout` parameter, and a `mutating` receiver of a view type | yes, restricted by rule 5 |
| `consuming` or `initializing` parameter or receiver | no: a view owns nothing, so `consume` at the call would be noise |
| Function or method result | yes, with the dependencies of rule 4 |
| `match` scrutinee and pattern bindings | yes; bindings inherit the scrutinee's dependencies |
| Protocol requirement and its witness | yes; a witness's `dependsOn` clause must match the requirement's exactly (§20.3) |
| Stored field of a `struct` or enum payload | no (phase 2) |
| `Array` or `Dict` element, key or value | no |
| Generic type argument, written or inferred, except to `Optional` and `Result` (so also `spawn`, `JoinHandle` and channels) | no |
| Top-level constant | no |
| Result of a subscript accessor or `init` | no (phase 1) |
| Result type of a function type, or a function value of a function with a `dependsOn` clause | no |

A rejected position is `type-checking.view-escapes`, except where an existing, more specific
diagnostic already rejects the type at that position (`linear-type-argument`,
`invalid-type-argument`, the §21 `spawn-target-*` checks); `view-escapes` is reported only for a
type that is otherwise valid there. A generic function may *mention* a view type in its signature
(`func total<T: P>(values: Span<T>)`); it is the type argument `T` that may not be non-escapable.

### 3. Dependencies

Every expression of non-escapable type has a **dependency set**: the sources whose storage it may
point into. A source is one of:

- a **place**: a root binding followed by stored-field steps (`.field`) and role-addressor steps
  (`[*]` through `array_element` or `dict_element`), the paths that §4.4.1 and §4.5.4 already
  compare. No other projection forms a place. A §4.5.2 `yield` accessor or any other computed value
  may yield storage that dies when it resumes, so a view of it is a view of a temporary;
- a **temporary**: an owned value with no binding;
- **static**: a string literal, or a top-level `let` constant of type `String`, which lives for the
  whole program.

| Expression | Dependency set |
|---|---|
| `text.view()` where `text` is a `String` place | `{ text }` |
| `values.span()` where `values` is an `Array<T>` place | `{ values }` |
| `text.view()` where `text` is anything else | `{ that temporary }` |
| A string literal used as a `StringView` | static |
| A view binding or parameter `v` | the set `v` holds at that point |
| A method on a view (`v.slice(...)`, `v.dropFirst(...)`) | `v`'s set (rule 4, view `self`) |
| A call with `dependsOn(p, q)` | the union of what the arguments for `p` and `q` contribute (rule 4) |
| An implicit conversion (rule 7) | `{ the argument as a place or temporary }` |
| A join after `if`, `match` or a loop | the union over incoming paths |

Path examples: `p.name.view()` depends on `{ p.name }`, so `&p.age = 1` remains allowed by
field-level disjointness (§4.4.1). `lines[i].view()` depends on `{ lines[*] }`, so any mutation of
`lines` conflicts, as with §4.4.2's index conservatism.

A view that depends on a temporary may not outlive the full expression that creates it:
`let v = readName().view()` is `semantic-analysis.view-of-temporary`. Bind the owner first,
`let name = readName()`, then `let v = name.view()`, so that the owner is visible to the reviewer.
The rule is about the view, not about when the temporary is destroyed (§4.1.1 destroys temporaries
at the end of their block); tying the view to the full expression keeps the rule independent of
that lowering choice.

Paths have no payload step. `opt` of type `String?` cannot be viewed in place: `match` copies the
payload (§7.1.2), so a view of it is a view of the copy. A payload step is left for phase 2.

### 4. Results and `dependsOn`

A function or method whose result type is non-escapable declares which parameters the result may
derive from, with a clause written between the `:` and the result type:

```joyeer
func trimSpaces(text: StringView): dependsOn(text) StringView { ... }
func firstLine(document: String): dependsOn(document) StringView { ... }
func greeting(): StringView { return "hello" }      // no clause: the result is static
```

`dependsOn` is a contextual keyword in that position only (like `linear`, it is an ordinary
identifier elsewhere); a type is never followed by `(`, so the parser needs two tokens of lookahead.
Each name must be a `borrowing` or `inout` parameter, or `self`, of the declaration. A clause that
names anything else, or appears on an escapable result, is `type-checking.invalid-dependency`.
Without a clause the result must be static.

The meaning of a name depends on the parameter's type, so there is one spelling:

- **Owning parameter** (`String`, `Array<T>`, any escapable type): the result *borrows the
  argument*. At the call site the argument contributes itself, as a place or a temporary.
- **View parameter**: the result *inherits the argument's dependencies*. At the call site the
  argument contributes its dependency set, not the parameter. This lets `trimSpaces` be chained and
  lets a parser advance through a view without locking anything except the original string.

Inside the body, every value that leaves the function must be covered by the declared names: an
owning parameter covers views of itself, a view parameter covers its own (opaque) set, and static
values are always covered. "Leaves" means a `return`, a trailing result expression, and the payload
of a `?` propagation, including a `return` in a `??` operand or a `match` arm. Anything else, such
as a view of a local `String`, is `type-checking.undeclared-dependency`; its help names the
parameter to add to `dependsOn`, or suggests `toString()`.

### 5. `inout` view parameters

An `inout` parameter of non-escapable type, or a `mutating` receiver of a view type, lets a helper
advance a caller's cursor:

```joyeer
func skipSpaces(rest: inout StringView) {
    while rest.count > 0 && rest[0] == 32 {
        &rest = rest.dropFirst(count: 1)
    }
}

// Returns the next field and advances past the separator; .None when rest is empty.
func nextField(rest: inout StringView, separator: UInt8): dependsOn(rest) Optional<StringView> { ... }
```

A value assigned to it must depend only on the parameter's own incoming set, or be static, so the
caller's dependencies cannot grow behind its back. Anything else is
`type-checking.undeclared-dependency`. For an `inout` view parameter, `dependsOn(rest)` inherits
the caller's set, as for any view parameter. `nextField` is the phase 1 replacement for `split`,
whose result would be an array of views.

### 6. How long a view keeps its sources borrowed

A source place is **view-borrowed** at a program point when some binding that may hold a view
depending on it is *possibly live* there: initialized on some path and not yet consumed,
reassigned or out of scope. This is the analysis 0015 already uses for linear values, run with
dependency sets.

A view that is not bound borrows its sources until the end of its **full expression**:

- In an assignment, that ends before §4.4.3 step 3, so `&s = trimSpaces(text: s).toString()` is
  accepted: the view ends before `s` is assigned.
- In a `match` or `while` condition whose own type is escapable, it ends with the scrutinee or
  condition, so `match s.view().firstIndex(of: 32) { .Some(i) => { &s = "" } ... }` is accepted.
- Only a `for` source and a `match` scrutinee whose type is itself non-escapable keep the view for
  the whole statement, because their bodies use it.

A bound view's borrow ends at the end of the binding's block, or earlier when the binding is ended
explicitly: `consume v`, or a whole reassignment, which replaces the set (a strong update). It
does not end at the binding's last use. Where a borrow ends is therefore marked in the source (a
block end, a `consume`, an assignment), although joins and reassignments are computed by flow
analysis. Diagnostics suggest `consume v` or an inner block.

While a source place is view-borrowed, any access that overlaps it (by the §4.5.4 path rules) and
could change or end its storage is `semantic-analysis.view-source-conflict`:

- an `inout` or `initializing` argument, or a `mutating` receiver;
- `consume`, or a `consuming` argument or receiver;
- assignment or compound assignment.

Reads, `borrowing` calls and ordinary copies of the source remain allowed. The diagnostic names the
conflicting access, the view binding with a secondary note at its creation, and the source.

A source must also outlive the bindings that may hold views of it. When a source's block ends while
such a binding is still in scope, which happens only when the source's block is strictly inside the
binding's block, that is `semantic-analysis.view-outlives-source`. A source declared later in the
*same* block as the view binding is accepted: views need no destruction, so the order in which the
two leave scope does not matter.

Within one call, existing exclusivity runs first: `f(v: s, t: &s)`, where `v` converts `s` to a view
(rule 7), is `type-checking.overlapping-access`, as a borrowing and an `inout` argument of `s` are
today. `view-source-conflict` reports only conflicts with views that outlive the statement or the
full expression.

Because no source can be mutated, moved or destroyed while a view of it is live, its buffer cannot
be reallocated or freed under the view. That is the whole soundness argument; there is no runtime
tracking.

### 7. Implicit conversion at borrowing parameters

An argument of type `String` passed to a `borrowing` parameter of type `StringView` converts to a
view of that argument. `Array<X>` likewise converts to `Span<X>`. The conversion depends on the
argument (a place, or the temporary for the duration of the call). It applies at no other position:
not to bindings, returns, `inout` parameters, or operators.

- **Generic parameters.** In inference (§20.4.1), an `Array<X>` argument for a `Span<T>` parameter
  binds `T` to `X` and then converts; a `String` argument for a `StringView` parameter converts.
  No other inference sees through the conversion.
- **Function values.** A call through a function value (§5.6.1) converts in the same way, keyed on
  the function type's `borrowing` parameter.
- **Redundant spelling.** `f(text: s.view())` remains valid. A warning with a fix-it removes the
  redundant `.view()`, so the one spelling AI output converges on is `f(text: s)`.

This is the one new implicit conversion. It is justified because it cannot copy, allocate or
transfer ownership; it only re-expresses the borrow the parameter already takes, and principle 2
is about mutation and ownership transfer, which stay marked. It lets a library write each text
function once over `StringView` and have it called with `String`, a view or a literal, instead of
keeping `String` and `StringView` overloads (§0.1 principle 4).

### 8. Operations (phase 1)

| Operation | `StringView` | `Span<T>` | Cost |
|---|---|---|---|
| Create | `text.view()`; a string literal | `values.span()` | O(1), no allocation |
| `count` | bytes | elements | O(1) |
| `v[i]` | `UInt8` | borrowing projection of `T` | O(1), bounds checked |
| `slice(start:end:)`, `prefix(count:)`, `suffix(count:)`, `dropFirst(count:)`, `dropLast(count:)` | yes | yes | O(1); trap `view range out of bounds` |
| `firstIndex(of:from:)` returning `Int?` | byte | `T: Equatable` | O(n) |
| `startsWith(prefix:)`, `endsWith(suffix:)` | yes | `T: Equatable` | O(n) |
| `==`, `!=` (`Equatable`, §20.13) | byte equality | when `T: Equatable` | O(n) |
| `for x in v` | bytes, without copying the source | elements, `T: Copyable` (each is copied, as in §6.3) | |
| `print(value:)` | yes | no | |
| `bytes()` | `Span<UInt8>` | | O(1) |
| `toString()` | owned copy | | O(n), allocates |
| `toArray()` | | owned copy, `T: Copyable` | O(n), allocates |

The owned conversions are named methods, never implicit, so every allocation is visible.

`for b in text` over a `String` keeps its current snapshot copy (§6.3), so existing loops that
mutate `text` keep compiling. `for b in text.view()` is the copy-free form, and it borrows `text`
for the loop.

**String literals.** A string literal becomes an operand without a type of its own, like a numeric
literal: it takes `StringView` (static) where the context or the other operand of `==` (§20.13.2)
expects one, and `String` otherwise. So `method == "GET"` compares a view with a static view
without allocating, and a string-literal pattern (§7) matches a `StringView` scrutinee. The
backend already emits literal bytes as constant data without creating a `String` (the
`joyeer_intrinsic_literal_address` intrinsic, §19.4.6); a static view points at that data. The IR
pattern table gains a `StringView` row next to `String`.

### 9. Lowering and runtime

- No new IR opcodes and no runtime functions. A view is a trivial two-word struct, so `copy` is a
  bit copy and no `destroy` or `$live` flag is emitted.
- `view()` reads the `String` halves with the existing `string_data` and `string_count`
  intrinsics; `span()` reads the array header fields. Element access uses an addressor role like
  `array_element`, emitted `alwaysinline`.
- The IR verifier gains one obligation: string-literal patterns accept a `StringView` scrutinee.
  Like every other ownership rule, the borrow is enforced by the frontend; the existing gap in
  ownership verification (see [IR verification](../impl/ir.md#5-verification)) is unchanged.

### 10. Concurrency

Views cannot be sent to a task or through a channel (rule 2: they are not type arguments). A
future scoped-task design may let a task borrow parent views for the duration of a scope; that
needs its own decision.

## Phases

1. **Phase 1 (this record):** `StringView`, `Span<T>`, rules 1-10, and adopting views in
   `Foundation` text helpers and `System.path`.
2. **Phase 2: non-escapable structs and enums.** A struct or enum with a non-escapable field or
   payload is itself non-escapable, by propagation, as linearity propagates (§4.1.1). Its dependency
   set is the union of its fields'. This lets a parser hold its input: `struct Lexer { var rest:
   StringView }`, with `mutating func next(): dependsOn(self) Optional<StringView>`. By rule 4, a
   token inherits the lexer's dependencies, so holding a token does not lock the lexer. Needs its
   own review of construction, `deinit` (forbidden on non-escapable types), pattern moves, a payload
   path step (rule 3), and subscript and `init` results.
3. **Phase 3: `MutableSpan<T>`.** Noncopyable and non-escapable, created by
   `&values.mutableSpan()`, which exclusively borrows `values` while live. Element writes need a
   mutable binding: `&span[i] = x`, `inout MutableSpan<T>` parameters.
4. **Later, separate decisions:** passing `Span<UInt8>` and `StringView` to restricted buffer imports
   (§19.4.3) as pointer and length; scoped tasks; heterogeneous `Dict` lookup by `StringView`.

## Consequences

**Easier.** Parsers, protocol handlers and path utilities run without per-token allocation.
Library text APIs take one parameter type. `for` over a view does not copy. Every allocation in text
code becomes a visible `toString()` or `toArray()`.

**Harder.**

- A view binding keeps its source borrowed until the end of its block. Code that mutates a source
  after its last use of a view must end the view (`consume v`) or use an inner block. This is the
  cost of rejecting option 5.
- Views cannot be stored in structs until phase 2. Phase 1 parsers keep a view in a local and pass
  it `inout` to helpers (rule 5).
- No `split` returning many views until views can be array elements; `nextField` is the cursor form.
- Concatenation does not accept views: `s + v` is a type error; write `s + v.toString()`. An
  appending API is a follow-up.
- `Dict<String, V>.get(key:)` needs `v.toString()` until heterogeneous lookup exists.
- An optional `String` cannot be viewed in place (rule 3).

**Compiler work, by stage.** This touches high-risk stages; implementation needs a
`type-system-reviewer` review.

| Stage | Work |
|---|---|
| Parser | `dependsOn(name, ...)` between `:` and the result type, in declarations and protocol requirements; Appendix C productions |
| Name resolution | resolve `dependsOn` names to parameters or `self` |
| Type checking | non-escapable classification and the `span_type` role; position checks (rule 2); dependency sets per expression; `dependsOn` coverage for returns and `?` (rule 4) and `inout` coverage (rule 5); witness matching of clauses; the borrowing-parameter conversion and its inference rule (rule 7); untyped string literals (rule 8) |
| Semantic analysis | view-borrow liveness over the 0015 "possibly live" data flow; full-expression ending; source conflicts and scope ends (rule 6); temporaries (rule 3) |
| Collections prelude | `StringView` and `Span<T>` declarations, roles and methods |
| IR, backend, runtime | the `StringView` literal-pattern row; confirm that views emit no `$live` flag and no destroy |

**Diagnostics.**

| ID | Reported when |
|---|---|
| `type-checking.view-escapes` | a non-escapable value is placed where rule 2 forbids it, and no more specific diagnostic applies |
| `type-checking.invalid-dependency` | `dependsOn` names something other than a `borrowing` or `inout` parameter or `self`, or the result is escapable |
| `type-checking.undeclared-dependency` | a value leaving the function (rule 4), or assigned to an `inout` view parameter (rule 5), depends on something not declared |
| `type-checking.witness-mismatch` (existing) | a witness's `dependsOn` clause differs from its requirement's |
| `semantic-analysis.view-of-temporary` | a view of a temporary outlives its full expression |
| `semantic-analysis.view-source-conflict` | a source is mutated, consumed, reassigned or exclusively accessed while a view binding that depends on it is live |
| `semantic-analysis.view-outlives-source` | a source's block ends inside the scope of a binding that may hold a view of it |
| `parser.unexpected-token` (existing) | `dependsOn` appears anywhere other than a result position |

Each conflict diagnostic carries a note at the view's creation and a help line naming `consume v`
or an inner block, so an AI repair loop has the fix in the message.

**Tests to write first.**

- Positive end-to-end fixtures: views of literals, top-level constants, locals, fields and array
  elements; slicing chains; `dependsOn` through owning and view parameters; `inout` cursor helpers
  and `nextField`; `Optional` view results through `match` and `?`; `for` over views; `==` and
  literal patterns with `StringView`; the conversion at borrowing parameters, through generic
  inference and through a function value; `toString()`/`toArray()` allocation balance; a `Span` of a
  linear `T`.
- Full-expression ending: an assignment whose right-hand side views its own target; a `match`
  scrutinee and a `while` condition of escapable type whose bodies mutate the source.
- One rejection fixture per diagnostic, including: a view through a user `yield` subscript (a
  temporary); mutation through an overlapping field path; `[*]` conservatism; a view held across a
  loop iteration that mutates the source; a join that adds a dependency; a `?` that propagates an
  undeclared dependency; returning a view of a local; a witness with a different clause; a view
  stored in an outer `var` from an inner block; `spawn` with a view input; a view in an array
  literal; a `consuming` view parameter.
- Accepted edge cases: a reassignment that ends a dependency; a source declared later in the same
  block; a `for` over a view whose body reassigns the view variable while the source stays borrowed.
- Diagnostic precedence: `f(v: s, t: &s)` reports `overlapping-access`; `view-escapes` yields to
  `linear-type-argument`, `invalid-type-argument` and `spawn-target-*`.
- Bounds traps for `slice` and `v[i]`, at `-O0` and `-O2`.
- A `benchmark/workloads` fixture that rewrites the web-server request and markdown paths with views and
  records allocation counts and copied bytes before and after (the cost gate).

## Decided questions

1. **Spelling.** `dependsOn(x)` between `:` and the result type. It reads naturally in the signature,
   needs no annotation category, and is unambiguous with two tokens of lookahead.
2. **Rule 7.** Adopted, with a fix-it for the redundant `.view()`. A borrow is already unmarked, so
   the conversion hides no mutation, copy or transfer.
3. **`StringView` and `Span<UInt8>`.** Both, linked by `v.bytes()`. `StringView` keeps text
   operations (printing, literals, a future UTF-8 validity invariant) off byte buffers.

## Open questions

1. **Last-use ending.** If corpus evidence shows that `view-source-conflict` with `consume v` fixes
   is a common AI repair, revisit option 5.
2. **Payload paths.** Whether phase 2's payload step should come earlier, given how often fern
   handles `String?` values.

## Review

A language-designer review on 2026-11-30, separate from the author, found two blocking issues; both
are fixed above:

- A `[*]` step through a user `yield` subscript could leave a view of storage that dies when the
  accessor resumes. Only stored fields and role addressors now form places (rule 3).
- Ending unbound views at the end of the statement rejected `&s = trimSpaces(text: s).toString()`
  and similar hazard-free code. Unbound views now end at the end of their full expression (rule 6).

Should-fix findings applied:

- the full list of contradicted spec sections;
- untyped string literals for `==` and patterns, with the IR pattern row;
- protocol witnesses, subscript and `init` results, and `mutating` receivers of view type;
- the conversion's interaction with inference and function values;
- `?` and `return` inside expressions as leaving values;
- the `span_type` role, `T: Copyable` for `for` over a `Span`, and `for` over `String` unchanged;
- temporary sources and the strict-nesting condition for `view-outlives-source`;
- the `String?` limitation;
- diagnostic precedence;
- static results without a clause.

Suggestions applied:

- no `consuming` view parameters;
- the redundant-`.view()` fix-it;
- deciding open questions 1-3;
- `v.bytes()`;
- softer wording about flow analysis;
- `nextField` in place of `split`;
- top-level `String` constants as static sources.

## Evidence

- Repository: 69 `substring(` calls in `lib/`, `tools/fern/` and `example/`; §6.3's documented copy
  on `for` over a variable; repeated `(text, start, end)` helpers in `example/web-server/src/`.
- Swift SE-0446 (non-escapable types) and SE-0447 (`Span`) show that views without lifetime
  parameters can be retrofitted onto a value-semantics language and keep library APIs simple.
- Rust's `&str` and `&[T]` show the performance case; the lifetime-annotation burden is what this
  design avoids.
- C++ `std::string_view` and `std::span` are the counterexample: zero-cost but unchecked, so a
  view can outlive its source. Rule 6 is what C++ lacks.
