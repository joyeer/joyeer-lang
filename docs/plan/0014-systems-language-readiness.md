# 0014: Systems-language readiness

- Status: in progress (updated 2026-11-30)
- Decisions: [0039](../decisions/0039-non-escaping-views.md) (proposed);
  the other records this plan needs are not written yet, and each is
  listed as a todo item below
- Spec: [§1](../../specs/01-lexical.md), [§2](../../specs/02-types.md),
  [§4](../../specs/04-memory.md), [§5](../../specs/05-expressions.md),
  [§8](../../specs/08-error-handling.md), [§9](../../specs/09-contracts.md),
  [§19](../../specs/19-c-interop.md), [§20](../../specs/20-protocols.md),
  [§21](../../specs/21-concurrency.md)

## Goal

Joyeer can host the systems programs its [preamble](../../specs/00-preamble.md)
targets, without giving up mutable value semantics. In such programs the code
that looks cheap must also be cheap:

- expensive copies are visible in the source;
- parsers work on borrowed views instead of copies;
- dictionary lookup is hashed;
- library code can be generic over closures and iterators;
- C-level work has a gated `unsafe` tier and a freestanding target;
- AI agents get machine-readable diagnostics and a measured feedback loop.

The plan comes from a whole-language review on 2026-11-30. Each item records a
direction, not an accepted rule. A rule is adopted only through a decision
record and a spec amendment.

## Definition of done

- Each design item has a decision record with status `accepted`.
  `language-designer` reviewed both the record and its spec text.
- Each implemented feature has failing-first tests in the matching
  [tests/](../../tests/) stage. It also has the reviewer sign-off that
  [AGENTS.md](../../AGENTS.md) requires for its area: `type-system-reviewer` or
  `ir-backend-reviewer`.
- [supported-features.md](../impl/supported-features.md) lists the new surface
  and no longer lists it under "Not implemented".
- Each performance item has a before-and-after measurement recorded with the
  [backend measurement procedure](../impl/backend.md).
- `scripts/validate.py` passes in Debug and Release on each supported platform.

## Current state

- **Copies are implicit.** `let b = a` on a `String`, `Array` or `Dict` copies
  the whole value ([§4.1](../../specs/04-memory.md#41-value-semantics-is-the-only-semantics)).
  There is no copy-on-write and no move on last use. The web-server example
  builds its request head with `head = head + chunk`, which is quadratic.
- **There are no views.** The library and examples contain 69 `substring(`
  copies. The view design is drafted in
  [decision 0039](../decisions/0039-non-escaping-views.md).
- **`Dict` scans linearly.** Keys are limited to `Int`, `Bool`, `UInt8` and
  `String`, and there is no `Hashable` protocol. Equality has its own protocol
  ([decision 0031](../decisions/0031-equatable.md)).
- **Abstraction tools are missing.** There are no closures
  ([§5.11](../../specs/05-expressions.md#511-closures)), generic methods,
  associated types or iteration protocol.
- **Optional operators are not implemented.** `??` is specified
  ([§5.12](../../specs/05-expressions.md#512-nil-coalescing-)), but `!` and
  `?.` are not, and neither is string interpolation.
- **Unsigned arithmetic wraps while signed arithmetic traps.** The wrapping
  operators `&+`, `&-` and `&*` are reserved but deferred
  ([§5.2](../../specs/05-expressions.md#52-arithmetic-comparison-logical-bitwise)).
- **C interoperation is restricted.**
  - Ordinary code has none of: typed pointers, C-layout structs, callbacks,
    varargs, 32-bit targets or a freestanding mode
    ([§19](../../specs/19-c-interop.md)).
  - Runtime code holds addresses as `Int` and converts them with `inttoptr`.
- **Tasks cannot share read-only data, and each task is one OS thread**
  ([§21](../../specs/21-concurrency.md)).
- **The backend misses easy optimizations.**
  - It emits `nounwind` on every function and `noalias` on address
    parameters, but no `readonly`, `nocapture` or `dereferenceable`.
  - Borrowed aggregates are passed by value.
  - Enum tags are `i32`, with no niche layout.
  - Every `deinit` type carries a `$live` byte that is checked at run time.
  - The [IR verifier](../impl/ir.md) checks neither ownership nor dominance for
    ordinary operands.
- **Tooling for AI agents is incomplete.**
  - Diagnostics have no JSON or SARIF output ([diagnostics](../impl/diagnostics.md)).
  - There is no formatter and no language server.
  - There is no evaluation suite that measures how well models write Joyeer.

## Todo

Each design item follows the
[feature workflow](../decisions/README.md#workflow-for-a-user-visible-feature):

1. a decision record;
2. a `language-designer` review;
3. the spec amendment;
4. failing tests;
5. the implementation;
6. the area reviewer.

An item below may cover several of these steps. When an item is too large
for one session, split it in this list before starting it.

### Phase 1: Quick wins and measurement

- [ ] Build an AI evaluation suite. It gives a model a fixed set of tasks and
  records three numbers: how often the first attempt compiles, how many repair
  rounds it needs, and how often the result is correct. Record a baseline
  before any syntax change in this plan, so that later items can be compared
  against it.
- [ ] Add JSON diagnostic output. It carries the stable diagnostic IDs, source
  spans, notes and fix-its. Document the format in
  [diagnostics.md](../impl/diagnostics.md) and add tests for it. Add SARIF
  output only if a consumer needs it.
- [ ] Record a backend performance baseline for the web-server example and the
  library benchmarks.
- [x] Emit `nounwind` on every function, and `noalias` on `inout` parameters,
  which the Law of Exclusivity
  ([§4.4](../../specs/04-memory.md#44-the-law-of-exclusivity)) guarantees.
  Get an `ir-backend-reviewer` review and record a performance comparison.
  Evidence: `LLVMBackendTest.MarksEveryDefinedFunctionNounwindWithAsyncUnwindTables`,
  `LLVMBackendTest.MarksExclusiveAddressParametersNoalias`,
  `IRModelTest.RejectsOneAddressPassedToTwoParametersOfACall` and
  `E2EExclusiveAddressParameters` at `-O0` to `-O3`; `ir-backend-reviewer`
  found nothing blocking. On Windows x64, `scripts/validate.py` passed with
  no retries: Debug CTest 2332/2332, Release CTest 2331/2331, and
  `fern test` 7/7 in both. The
  [measurement](../impl/backend.md#function-attribute-sample) shows no
  speedup. Windows ARM64, Linux and macOS have not been validated.
- [ ] Emit `readonly`, `nocapture` and `dereferenceable` wherever lowering can
  prove them. Get an `ir-backend-reviewer` review. Because `noalias` gave no
  speedup, measure before choosing which to emit.
- [ ] Copy `signatureAttributes` to direct call sites explicitly, instead of
  copying the callee's whole attribute list, which works today only because
  `uwtable` is added after every body is emitted.
- [ ] Pass borrowed aggregates above a size threshold by pointer, marked
  `readonly noalias`. Check that compile time for derived `==` improves.
- [ ] Bind string literals to the compiler's built-in symbols, so that a user
  `struct String` cannot change what `"abc".count` means. Write the failing
  name-resolution test first, then get a `type-system-reviewer` review.
- [ ] Write a decision record that makes unsigned overflow trap and implements
  `&+`, `&-` and `&*` for intentional wrapping. Then amend
  [§5.2](../../specs/05-expressions.md#52-arithmetic-comparison-logical-bitwise).
- [ ] Implement trapping unsigned arithmetic and the wrapping operators, and
  migrate the library and examples. Get a `type-system-reviewer` review.

### Phase 2: Performance model

- [x] Draft the views record, covering `StringView` and `Span<T>` with
  `dependsOn`, and get a `language-designer` review. Evidence:
  [decision 0039](../decisions/0039-non-escaping-views.md) and its Review
  section, where blockers B1 and B2 and items S1 to S10 are resolved.
- [ ] Amend the spec sections listed in the header of decision 0039, and add
  §4.11 "Views". Get a `language-designer` review of the spec text and set the
  record to `accepted`.
- [ ] Write the failing tests listed in decision 0039, across the parser, type
  checking, semantic analysis and end-to-end stages, including its
  performance cost gate.
- [ ] Implement views phase 1 in the frontend: the types, the positions where
  views may appear, `dependsOn`, and the implicit conversion. Get a
  `type-system-reviewer` review.
- [ ] Implement view borrow tracking in semantic analysis: borrow duration and
  the conflict, outlive and temporary diagnostics. Get a
  `type-system-reviewer` review.
- [ ] Lower views and add their library operations. Get an
  `ir-backend-reviewer` review.
- [ ] Migrate the `substring` call sites in the library and the web-server
  example to views, and record the performance difference.
- [ ] Write a decision record for two-level copyability:
  - trivially copyable types copy implicitly;
  - heap-owning types need an explicit `copy x`;
  - the last use of a value moves it.
  
  Settle how this interacts with
  [decision 0015](../decisions/0015-noncopyable-and-linear-types.md), then get
  a `language-designer` review.
- [ ] Amend [§4.1.1](../../specs/04-memory.md#411-copyability) and
  [§4.6](../../specs/04-memory.md#46-copy-elision) for explicit copies and
  move on last use.
- [ ] Implement move on last use, with tests. Get a `type-system-reviewer`
  review.
- [ ] Implement the explicit `copy` requirement with a fix-it, and migrate the
  library, examples and Fern.
- [ ] Write a decision record for a `Hashable` protocol with opt-in derived
  conformances, modeled on
  [decision 0031](../decisions/0031-equatable.md). Get a `language-designer`
  review, then amend [§20](../../specs/20-protocols.md).
- [ ] Implement `Hashable` and its derived conformances, with tests.
- [ ] Replace the linear `Dict` scan with an open-addressing, SwissTable-style
  hash table in the library. Allow any `Hashable` key, and record benchmarks.

### Phase 3: Expressiveness

- [ ] Write a decision record for non-escaping closures. They are second-class
  values that borrow their captures and need no heap allocation. Get a
  `language-designer` review, then amend
  [§5.11](../../specs/05-expressions.md#511-closures).
- [ ] Implement non-escaping closures. Get `type-system-reviewer` and
  `ir-backend-reviewer` reviews.
- [ ] Write a decision record for generic methods, then implement them.
- [ ] Add `map`, `filter` and `sort(by:)` to `Array`, and `map` and `mapErr`
  to `Optional` and `Result`, using closures.
- [ ] Write a decision record for associated types in protocols, then
  implement them.
- [ ] Write a decision record for an `Iterator` protocol and `for` over any
  type that conforms to it, then implement it.
- [ ] Write a decision record for escaping closures that take ownership of
  their captures, then implement them.
- [x] Implement `??` as specified in
  [§5.12](../../specs/05-expressions.md#512-nil-coalescing-) and
  [§8.5](../../specs/08-error-handling.md#85--coalescing).
  Evidence: `LexerTest.ScansNilCoalescingOperator`,
  `TypeCheckingTest.NilCoalescingHandlesOptionalResultNeverAndOwnership`,
  `SemanticAnalysisTest.NilCoalescingConditionalConsumeAndNeverDefaultControlFlow`,
  and `E2ENilCoalescingO0..O3` pass on Windows ARM64 Debug; reviewed by
  `language-designer`, `type-system-reviewer`, and `ir-backend-reviewer`.
- [ ] Write a decision record for force unwrap `!` and optional chaining `?.`,
  then implement both.
- [ ] Write a decision record for error conversion in `?`, so that wrapping
  one error does not need a `match`. Amend
  [§8](../../specs/08-error-handling.md) and implement it.
- [ ] Replace the 24 hand-written `UInt8` byte constants in the web-server
  example with the byte literals that [§1](../../specs/01-lexical.md) already
  defines, such as `b'\n'`.
- [x] Write a decision record for string interpolation, then implement it.
  Evidence: [decision 0046](../decisions/0046-string-interpolation.md) accepted
  after `language-designer` review; specs §1.5, §1.7, §5.13, §20.10, Appendix A/C
  amended; verified by `LexerTest.ScansStringInterpolationEscapesAndNesting`,
  `ParserTest.ParsesStringInterpolationAndRejectsMalformedOrPatternForms`,
  `TypeCheckingTest.StringInterpolationTypesRestrictionsAndOwnership`,
  `SemanticAnalysisTest.StringInterpolationControlFlowAndEarlyExit`,
  `RuntimeCoreObjectSymbols`, and `E2EStringInterpolationO0..O3` on Windows ARM64
  Debug; reviewed by `type-system-reviewer` and `ir-backend-reviewer`.
- [ ] Write a decision record that settles the `&` rule: one rule for argument
  markers and assignment. Compare the options on the evaluation suite.
- [x] Write a decision record that requires `consume` only when moving out of
  a named place, not on literals or other temporaries.
  Evidence: [decision 0047](../decisions/0047-rvalue-consume-elision.md) accepted
  after `language-designer` review; specs §4.2, §4.3, §5.6.1, §20.12.5, §21.2/7/9.6
  amended; verified by `TypeCheckingTest.RvalueConsumeElisionForArgumentsAndReceivers`
  and `CollectionRoleTest.OwnedElementArgumentClassificationPrecedesSubstitution`
  on Windows ARM64 Debug; reviewed by `type-system-reviewer`.

### Phase 4: Systems reach

- [ ] Write a decision record for the gated `unsafe` tier: typed
  `UnsafePointer<T>` and a module opt-in that the Fern manifest records.
  Build it on the authorized units of
  [decision 0005](../decisions/0005-runtime-unsafe-memory.md) and
  [decision 0038](../decisions/0038-scoped-native-memory.md).
- [ ] Implement typed pointers in the `unsafe` tier. Get an
  `ir-backend-reviewer` review.
- [ ] Replace the `Int` addresses and `inttoptr` in the runtime with the typed
  pointer intrinsic, and check that alias analysis improves. The
  [function attribute sample](../impl/backend.md#function-attribute-sample)
  shows the target: `array_index` reloads the array header after every
  element store.
- [ ] Write a decision record for `@repr(C)` structs, then implement them in
  [§19](../../specs/19-c-interop.md).
- [ ] Write a decision record for C function-pointer callbacks, then implement
  them.
- [ ] Write a decision record for calls to C variadic functions, then
  implement them.
- [ ] Write a decision record for a freestanding target with no runtime and no
  host operations, then implement it with a test that runs without the
  runtime.
- [ ] Add a 32-bit target and run the full validation gate on it.
- [ ] Write a decision record for scoped tasks that borrow parent data
  read-only for the lifetime of the scope. Amend
  [§21](../../specs/21-concurrency.md) and implement them.
- [ ] Run tasks on a thread pool instead of one OS thread per task, and remove
  the limit of 256 unjoined tasks.

### Phase 5: Implementation quality

- [ ] Add an IR ownership verifier: every owned value is consumed exactly once
  on every path. Add dominance checks for ordinary operands. Get an
  `ir-backend-reviewer` review.
- [ ] Track `deinit` liveness at compile time. Keep the runtime `$live` flag
  only where a value may or may not have been moved.
- [ ] Use a `UInt8` enum tag, and store an absent `Optional` in a niche, such
  as a null pointer in `Optional<String>`.
- [ ] Generate per-type element copy and destroy in the collection library,
  replacing indirect callbacks on hot paths.
- [ ] Add per-thread caches to the allocator, and count allocations only in
  Debug and test builds.
- [ ] Cache checked module interfaces or objects for the standard library and
  runtime, so that a build does not recompile them from source.
- [ ] Run code generation in parallel, one unit per job.

### Phase 6: AI tooling

- [ ] Write a decision record for contracts in declarations (`requires` and
  `ensures`). It reopens the style choice in
  [§9.1](../../specs/09-contracts.md#91-contract-style-in-joyeer).
- [ ] Write a decision record for effect or capability annotations in
  signatures, such as no I/O, no network or no panic.
- [ ] Add a lossless syntax tree to the parser
  ([parser notes](../impl/parser.md)).
- [ ] Build a canonical formatter on the lossless tree, and check that its
  output is idempotent on the library and examples.
- [ ] Build a language server with diagnostics, go-to-definition and hover.

## Open questions

- **Copyability:** do explicit copies and move on last use replace the
  implicit-copy rule for every heap type, or only for types that opt out of
  implicit copying? The copyability record settles this.
- **Ending a view at its last use** instead of at block end. This is deferred
  in [decision 0039](../decisions/0039-non-escaping-views.md), and the answer
  should follow the copyability record.
- **`Dict` iteration order:** should it be insertion order, an unspecified
  order, or a deterministic hash order? The hash-map record settles this.
- **Contracts:** whether declared contracts replace `precondition` calls in
  the body, or add to them. The contracts record settles this.
- **The `unsafe` tier:** whether it extends authorized units or replaces them.
  The `unsafe` record settles this.

## Out of scope

- Rust-style lifetime parameters, garbage collection and reference counting.
  Decision 0039 rejects these.
- Shared mutable state between tasks. Decision
  [0013](../decisions/0013-concurrency-model.md) excludes it.
- Classes and inheritance.

## Progress log

- 2026-11-30: Emitted `nounwind`, `uwtable` and `noalias` on address
  parameters. Added a verifier rule against one address passed to two
  parameters. Recorded a neutral performance sample, and added the
  direct-call attribute item. Corrected the byte-literal item: `b'\n'`
  already exists. Windows x64 `scripts/validate.py` passed in Debug and
  Release.
- 2026-11-30: Created the plan from the language review. Decision 0039 is
  drafted and reviewed by `language-designer`.
