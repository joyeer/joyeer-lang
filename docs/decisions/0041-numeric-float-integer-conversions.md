# 0041: Explicit conversions between integer and floating-point types

- Status: accepted (2026-12-03, implemented and reviewed)
- Spec: amends [§1.4](../../specs/01-lexical.md#14-keywords-full-reserved-list),
  [§3.1.1](../../specs/03-declarations.md#311-top-level-constants),
  [§5.1](../../specs/05-expressions.md#51-operator-precedence) and
  [§5.2.1](../../specs/05-expressions.md#521-numeric-conversion) (renamed
  "Numeric conversion"),
  [Appendix A](../../specs/appendix-a-reserved.md), and
  [Appendix C](../../specs/appendix-c-grammar.md)

## Context

Joyeer previously restricted `x as T`, `x &as T`, and `x as? T` to
integer-to-integer conversions (§5.2.1). There was no way in ordinary Joyeer
code to convert between integer types (`Int`, `UInt`, `Int8`..`Int64`,
`UInt8`..`UInt64`) and floating-point types (`Float`, `Double`), or between
`Float` and `Double`.

This blocks numerical, graphics, layout, and UI work — including
[plan 0017](../plan/0017-desktop-ui-framework.md) — where pixel counts, DPI
scaling, Flexbox layout (`Float`), color channels (`UInt8` <-> `Float`), and
timing measurements (`Int` nanoseconds -> `Double` milliseconds) cross between
integers and floating-point numbers.

The design must preserve Joyeer's core rules:
- **No implicit numeric conversion** (§2.1, §0.1 principle 2).
- **Predictable, optimization-independent trapping** on invalid conversions
  (§0.1 principles 4–5): undefined behavior / poison in LLVM
  `fptosi`/`fptoui` for NaN, infinity, or out-of-range floats must never be
  exposed.
- **One clear spelling per intent** (`as` for trapping / total numeric
  conversions, `as?` for fallible range-checked conversions, `&as` for
  integer-only wrapping/bit-truncating conversions).

## Options considered

1. **Extend `as` and `as?` to cover all numeric conversions (`Int`/`UInt` <->
   `Float`/`Double`, `Float` <-> `Double`, and floating-point identity casts),
   keeping `&as` integer-only.**
   - *Integer -> Float/Double*: always succeeds using IEEE 754 round-to-nearest,
     ties-to-even (`sitofp` / `uitofp`). Large 64-bit integers may lose low
     significand bits when converted to `Float` or `Double`.
   - *Float/Double -> Float/Double*: identity casts preserve bit-exact IEEE 754
     values (including `-0.0` and `NaN`); `Float -> Double` is exact (`fpext`);
     `Double -> Float` uses IEEE 754 round-to-nearest, ties-to-even (`fptrunc`,
     overflowing finite magnitudes to signed infinity and preserving `NaN`).
   - *Float/Double -> Integer*: truncates toward zero (drops any fractional
     part). Because IEEE 754 floats can hold `NaN`, `±Infinity`, or magnitudes
     whose truncated value is outside `[T.min, T.max]`:
     - `x as IntN` / `x as UIntN` **traps** (`float conversion out of range`) in
       every build when `x` is `NaN`, infinite, or its truncated integer value
       is not representable in `T`.
     - `x as? IntN` / `x as? UIntN` returns `Result<T, ConversionError>`:
       `.Ok(converted)` when `x as T` would succeed, `.Err(.OutOfRange)` when
       `x as T` would trap, never trapping.
   - *`&as`*: remains integer-to-integer bit-truncating/extending only.
     Rejecting `&as` on floating-point operands (even identity casts) avoids
     confusion between bit-recasting (`float_bits`) and saturating or wrapping
     float-to-int conversion.
2. **Saturating float-to-int (`x as T` clamps NaN to `0` and overflow to
   `T.min`/`T.max`, like Rust `as`).**
   - Silent clamping hides bugs (such as `NaN` layout coordinates silently
     turning into `0`), conflicting directly with Joyeer's trapping integer
     arithmetic and trapping integer `as`. Rejected.
3. **Named prelude conversion functions (`intToFloat`, etc.) instead of
   extending `as`.**
   - Creates 20+ pairwise names across 10 integer types and 2 float types,
     increasing variance for AI authors and breaking consistency with existing
     `x as T` / `x as? T`. Rejected.

## Decision

Adopt **Option 1**:

1. **Permitted numeric conversion matrix.** The numeric types are the 10
   integer types (`Int`, `UInt`, `Int8`..`Int64`, `UInt8`..`UInt64`, where
   `Int`/`Int64` and `UInt`/`UInt64` remain distinct source types participating
   identically by signedness and 64-bit width) and the 2 floating-point types
   (`Float`, `Double`):

   | Conversion | `x as T` | `x as? T` | `x &as T` |
   |---|---|---|---|
   | Integer -> Integer | Traps if out of range (existing) | `.Err(.OutOfRange)` if out of range (existing) | Two's-complement truncate/extend (existing) |
   | Integer -> `Float`/`Double` | IEEE 754 round-to-nearest-even (total, never traps) | Always `.Ok(x as T)` | Rejected (`type-checking.invalid-operator-operands`) |
   | `Float`/`Double` -> `Float`/`Double` (including identity) | Identity bit-exact; `fpext`/`fptrunc` round-to-nearest-even (total, never traps) | Always `.Ok(x as T)` (including `NaN`, `±Inf`) | Rejected (`type-checking.invalid-operator-operands`) |
   | `Float`/`Double` -> Integer | Truncate toward zero; **traps** on `NaN`, `±Inf`, or truncated value outside `[T.min, T.max]` | Truncate toward zero; `.Err(.OutOfRange)` iff `x as T` would trap | Rejected (`type-checking.invalid-operator-operands`) |

   `as?` checks **only** target integer range (and `NaN`/infinity for
   float-to-integer): it does not reject fractional truncation (`1.5 as? Int` is
   `.Ok(1)`), significand rounding (`Int64 -> Float`), or `Double -> Float`
   overflow to infinity.

2. **Exact IEEE 754 range checks for `Float`/`Double` -> Integer.** Using
   ordered IEEE 754 comparisons (`fcmp ogt`/`oge` and `fcmp olt`, which
   automatically evaluate to `false` for `NaN`, `+Inf`, and `-Inf`), let `p` be
   the source significand precision (`p = 24` for `Float`, `p = 53` for
   `Double`) and `N ∈ {8, 16, 32, 64}` be the target integer bit width:
   - **Unsigned `N`-bit target:** valid iff `x > -1.0` (`ogt`) and `x < 2^N`
     (`olt`). Both `-1.0` and `2^N` are exact in both binary32 and binary64 for
     all `N ∈ {8, 16, 32, 64}`. Values in `(-1.0, 0.0]` (such as `-0.9` and
     `-0.0`) truncate to `0` and succeed; `-1.0` and values `>= 2^N` fail.
   - **Signed `N`-bit target with `N - 1 < p`** (`Float -> Int8, Int16`;
     `Double -> Int8, Int16, Int32`): valid iff `x > -(2^(N-1) + 1)` (`ogt`)
     and `x < 2^(N-1)` (`olt`). Both bounds are exact in the source format; e.g.
     `-128.9 as Int8` truncates to `-128` and succeeds, while `-129.0 as Int8`
     fails.
   - **Signed `N`-bit target with `N - 1 >= p`** (`Float -> Int32, Int64, Int`;
     `Double -> Int64, Int`): valid iff `x >= -2^(N-1)` (`oge`) and
     `x < 2^(N-1)` (`olt`). Because the ULP at magnitude `2^(N-1)` is at least
     `2` (`256` for `Float` at `2^31`, `2048` for `Double` at `2^63`), no float
     value exists in `(-2^(N-1) - 1, -2^(N-1))`, and `-(2^(N-1) + 1)` is not
     representable in the source format. Both `-2^(N-1)` and `+2^(N-1)` are
     exact powers of two, and the largest representable float `< 2^(N-1)` is
     strictly `<= 2^(N-1) - 1`.

   This single general rule is shared by the LLVM backend and the compile-time
   constant evaluator and guarantees LLVM `fptosi`/`fptoui` is never executed
   on `NaN`, infinity, or an out-of-range operand at any `-O` level.

3. **Literal operands** (including optionally negated literals and parenthesized
   literals; unary `~` and other operators are not numeric literals):
   - With `as` (for any numeric `T`) and `&as` (for integer `T`), an integer
     literal takes target type `T` (including `Float`/`Double` under `as`,
     e.g., `1 as Float`, `-1 as Float`, `0x10 as Float`, `1_000 as Double`,
     `18446744073709551615 as Float`). `&as` validates its integer-only target
     before applying contextual literal typing so `1 &as Float` and
     `1e40 &as Float` report `type-checking.invalid-operator-operands`.
   - With `as`, a floating-point literal cast to `Float` or `Double` takes
     target type `T` directly (direct rounding with no double-rounding;
     unrepresentable overflow/underflow literals such as `1e40 as Float` or
     `1e-50 as Float` fail at compile time with
     `type-checking.invalid-numeric-literal`).
   - With `as`, a floating-point literal cast to an integer type (`1.9 as Int`,
     `-1.9 as Int`, `-0.9 as UInt8`, `300.0 as UInt8`) stays `Double` and
     converts via truncation and range checking (so `300.0 as UInt8` and
     `-1.0 as UInt8` compile and trap at runtime in executable code, or fail at
     compile time in a top-level constant).
   - With `as?`, integer literals stay `Int` and floating-point literals stay
     `Double`, so out-of-range literals evaluate to `.Err(.OutOfRange)`
     (`300.0 as? UInt8`, `-1.0 as? UInt8`) and `1e40 as? Float` evaluates to
     `.Ok(+Inf)`.

4. **Top-level constants (§3.1.1).**
   - Integer -> `Float`/`Double`, `Float`/`Double` -> `Float`/`Double`, and
     in-range `Float`/`Double` -> integer `as` conversions are allowed in
     top-level constants (`as?` remains disallowed in constants; `&as` remains
     integer-only).
   - An out-of-range, `NaN`, or infinite `Float`/`Double` -> integer `as`, or a
     `Double -> Float` `as` that overflows to non-finite `±Infinity`, is a
     compile-time error (`ir-lowering.invalid-constant`), consistent with
     constant evaluation rejecting non-finite floating-point arithmetic.

5. **Diagnostics and non-numeric types.**
   - Non-numeric types (`Bool`, `Char`, `String`, structs, enums, function
     types, `Void`, `Never`, type parameters) remain rejected for `as`, `as?`,
     and `&as` with `type-checking.invalid-operator-operands`.
   - `&as` with `Float` or `Double` on either side uses the existing
     `type-checking.invalid-operator-operands` ID with a targeted message/help
     pointing to `as` or `as?`.

## Consequences

- **Frontend (`compiler/frontend/typechecking/expressions.cpp`)**: extend
  `checkCast` to allow numeric conversions per the matrix; restrict
  `isNumericLiteral` to literals, unary `-`, and parentheses so `~1 as Float`
  cannot coerce `1` to `Float` inside `~`.
- **Constant evaluation (`compiler/ir/constants.cpp`)**: support numeric `as`
  using the exact IEEE 754 bounds above and reject out-of-range float-to-int
  and non-finite `Double -> Float` constant results.
- **IR, verifier, and LLVM backend**: following
  [Decision 0028](0028-ir-opcode-set.md), extend the consolidated
  `Opcode::convert` (rejecting `ConversionMode::wrapping` when either operand
  or result is floating-point) and generalize `integerFits` (or `fits`) for
  float-to-integer range checks. Lower total `as?` conversions directly to
  `.Ok(converted)` without a redundant check branch. Lower `Float`/`Double` ->
  integer `convert` and `fits` with the exact ordered comparisons above before
  `fptosi`/`fptoui`.
- **Tests**: cover every `(Float, Double)` x all 10 integer widths boundary
  case (especially the `Float -> Int32` `-2^31` / `-2^31 - 256` / `2^31 - 128`
  / `2^31` boundary), total conversions, identity casts preserving `-0.0`/`NaN`,
  literal edge cases, top-level constants, negative `&as`/non-numeric
  diagnostics, and IR verifier checks at `-O0` and `-O2`.

## Review

Reviewed by `language-designer` on 2026-12-03. All five blockers (B1–B5) and
suggestions (R1–R4) were addressed in this revision:
- **B1**: Fixed the `Float -> Int32` lower bound (`x >= -2^31` via `oge`,
  generalized by `N - 1 < p` vs `N - 1 >= p`) and aligned Consequences text.
- **B2**: Preserved all existing §5.2.1 normative rules and specified range
  checking on the *truncated* integer value.
- **B3**: Kept existing `type-checking.invalid-operator-operands` with targeted
  help text for `&as` on floats.
- **B4**: Added top-level constant evaluation rules (§3.1.1), including
  rejecting non-finite `Double -> Float` constant results.
- **B5**: Added identity float casts (`Float -> Float`, `Double -> Double`) and
  complete literal edge cases (including `isNumericLiteral` restriction).
- **R1–R4**: Clarified `as?` range-only contract and Swift precedent, confirmed
  `Int`/`Int64` and `UInt`/`UInt64` distinctness, aligned IR changes with
  Decision 0028, and updated §1.4, §3.1.1, §5.1, §5.2.1, Appendix A, and
  Appendix C.

## Evidence

- Required as the single Phase 0 language prerequisite for
  [plan 0017](../plan/0017-desktop-ui-framework.md) (GPU vertex/color buffers,
  DPI scaling, and pure-Joyeer Flexbox layout).
- Precedent for trapping truncating float-to-int conversions: Swift's trapping
  `Int(x)` initializer (which truncates toward zero and traps on NaN, infinity,
  or out-of-range values; contrast with Swift's `Int(exactly:)`, which rejects
  fractional parts and is *not* what Joyeer's `as?` does).
- Precedent for exact IEEE 754 bounds avoiding `fptosi`/`fptoui` poison/UB:
  LLVM LangRef specification of `fptosi` and `fptoui`.

