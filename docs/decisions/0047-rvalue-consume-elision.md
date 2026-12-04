# 0047: Rvalue `consume` elision

- Status: accepted (2026-12-04), after `language-designer` review whose findings (B1–B4, S1–S4) are folded in below
- Spec: amends [§4.2 / §4.3](../../specs/04-memory.md#43-call-site-markers--and-consume),
  [§5.6.1](../../specs/05-expressions.md#561-function-values-and-calls-through-them),
  [§20.12.5](../../specs/20-protocols.md),
  [§21.2 / §21.7 / §21.9.6](../../specs/21-concurrency.md), and
  [Appendix C](../../specs/appendix-c-grammar.md)

## Context

Under [§4.3](../../specs/04-memory.md#43-call-site-markers-always-explicit),
passing any value to a `consuming` parameter or calling a `consuming` method
currently requires writing `consume` at the call site, even when the argument or
receiver is a literal or temporary rvalue with no named storage:

```joyeer
let handle = spawn(
    function: readFileWorker,
    input: consume ReadFileJob(path: path, reply: consume reply))
let _ok = consume job.reply.send(action: consume .FileLoaded(path: p, lines: lines))
let res = UI.runApp(options: opts, initialState: consume CounterState(count: 0), ...)
```

Both [plan 0014](../plan/0014-systems-language-readiness.md) Phase 3 and
[plan 0017](../plan/0017-desktop-ui-framework.md) Phase 3 note that `consume`
exists to make **destructive moves out of named storage** visible to human
reviewers (so a reviewer sees why a variable becomes uninitialized afterwards).
A literal (`5`, `"hi"`), enum constructor (`.FileLoaded(...)`), struct
constructor (`ReadFileJob(...)`), array literal (`[1, 2]`), or function call
result (`makeJob()`) has no named storage that becomes uninitialized, so
requiring `consume` on rvalue temporaries adds noise without review value.

## Options considered

1. **Keep requiring `consume` on all `consuming` arguments and receivers, including rvalues.**
   - Noisy in UI, builder, and concurrency code; contradicts the reason `consume`
     exists (signaling invalidation of named storage). Rejected.
2. **Require `consume` ONLY on place expressions; forbid `consume` on rvalues.**
   - Breaks hundreds of existing call sites and tests (`spawn(..., input: consume 1)`,
     `consume ReadFileJob(...)`) with churn and zero safety gain. Rejected.
3. **Require `consume` on place expressions; allow omitting `consume` on rvalue temporaries (chosen).**
   - Moving out of any **place expression** (a local variable, parameter, top-level
     binding, struct field `s.f`, or subscript `a[i]`, looking through parentheses)
     still strictly requires `consume` (`type-checking.invalid-consume-argument`).
   - Passing a non-place **rvalue temporary** (literal, constructor, call result,
     binary/prefix/if/match/interpolation/array/dict expression, etc.) to a
     `consuming` parameter (direct call or function-value call) or as the receiver
     of a `consuming` method requires no `consume` marker. Writing `consume` on a
     temporary remains accepted (e.g., for emphasis or compatibility), except
     where explicitly forbidden (such as default parameter expressions, §3.2.5).

## Decision

1. **Definition of place vs rvalue.** Using `isPlaceExpression` (unwrapping `(...)`):
   - **Place expressions** (require explicit `consume`): `NameExprSyntax`
     (local, parameter, pattern binding, top-level constant),
     `MemberExprSyntax` (struct fields and module-qualified constants `Mod.CONST`,
     and projections off temporaries `make().f`, except enum cases and
     module-qualified function values), and `SubscriptExprSyntax` (`a[i]`,
     `make()[0]`).
   - **Rvalue temporaries** (omit `consume` as the canonical style; optional
     `consume` remains accepted for compatibility except where forbidden such as
     default parameter expressions §3.2.5): literals, `()`, string
     interpolations, enum case constructors (`Color.Red`, `.Ok(x)`), struct
     constructors (`Point(x: 1, y: 2)`), function values (`square`,
     `Mod.square`), function/method calls (including parenthesized consuming or
     mutating calls `(consume b.step())` and `(&a.removeLast())`), operators
     (`+`, `as`, `as?`, `&as`, `??`), optional chaining (`?.`), postfix `?` and
     `!`, array/dictionary literals, `if`/`match` expressions, and `Never`
     expressions.
2. **Consuming call arguments (`direct`, `method`, `function value`) & B1/B2 fixes.**
   - Passing an rvalue temporary to a `consuming` parameter without `consume` is
     valid (fixing `isConsumable` for `(consume b.step())`, `(&a.removeLast())`,
     and `Mod.fn`).
   - Passing a **consumable** place expression without `consume` reports
     `type-checking.invalid-consume-argument` with a `consume` fix-it.
   - Passing a **non-consumable** place/projection expression (`make().f`,
     `make()[0]`, `s[0]` on `String`, borrowing/`inout` parameter) without
     `consume` reports the root-cause diagnostic directly without a misleading
     `insert 'consume'` fix-it.
3. **Consuming method receivers.**
   - Calling a `consuming` method on an rvalue temporary receiver (e.g.
     `makeBuilder().finish()`, `(consume b.step()).finish()`) without `consume`
     is valid, **except** for stored-receiver library methods
     (`@compiler_role(container_end)` / `@compiler_role(stored_consumer)`:
     `JoinHandle.join()`, `ChannelSender.close()`, `ChannelReceiver.close()`,
     and `Array.consumeEmpty()`, which already reject temporary receivers).
   - Calling a `consuming` method on a place receiver (`b.finish()`, `s.f.finish()`)
     still requires `consume` (`consume b.finish()`).
4. **Owned argument contexts (`Array.append`) & no change to `&` / `borrowing`.**
   - `Array.append(element:)` remains distinct solely because it accepts an
     unmarked copyable place (copying it instead of consuming it).
   - `&` stays mandatory for `inout`/`initializing` parameters and `mutating` receivers.
5. **No runtime or IR change.** Lowering already moves rvalue temporaries
   identically whether or not `consume` was written. Existing unit tests that
   specifically asserted rejection of unmarked rvalues (`spawn(..., input: 1)`,
   `c.send(value: 5)`, `put(number: 2)`) are updated to test place expressions
   for their negative cases and rvalues for their positive cases.

## Consequences

- Cleaner, lower-noise authoring for `spawn`, `Channel.send`, `UI.runApp`,
  `UI.TaskReply.send`, and builder chaining (`makeBuilder().build()`).
- Zero loss of ownership visibility: every destructive move out of a named place
  (`consume reply`, `consume handle.join()`) stays explicit at the call site.
- 100% backwards-compatible with existing Joyeer code.
