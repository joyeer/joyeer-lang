# AGENTS.md - Joyeer Language

> Joyeer is a general-purpose programming language for the AI era.
> AI writes code; humans review it. No GC. Zero-cost abstractions.
> Built to create modern replacements for legacy software.

Value semantics and deterministic destruction are core design constraints.
Read any directory-specific `AGENTS.md` before changing that area.

## Essential commands

Ensure the prerequisites in [docs/building.md](docs/building.md) are available.
On Windows, use an MSVC Developer shell matching the target architecture.

For local verification, follow the [build and test commands](docs/building.md#configure-build-and-test)
with the native Debug preset for your platform. The Debug presets enable the
backend test hooks needed by `E2EOptimizedDebugInfoIsVerified`.

- Build out of source; never run `cmake .` at the repository root. Keep
  separate build trees for each architecture.
- Reconfigure after adding or removing registered fixtures or test targets.
- Keep toolchain provisioning separate from configure, build, and test.
  Agents may provision host tools only on explicit request and on the
  developer-approved host. Follow the
  [dependency policy](docs/building.md#dependency-policy), including its
  distinction between host tools and pinned CMake dependencies.

## Architectural constraints

The compiler is C++20, the runtime is Joyeer (built by the in-tree compiler; its C headers
are the ABI for native libraries), and the build uses CMake + Ninja.

```text
source -> lexer -> parser -> name resolution -> type checking
       -> semantic analysis -> verified Joyeer IR -> LLVM IR objects
       -> LLVM code generation + LLD + JoyeerRuntime -> native executable
```

- LLVM code generation and LLD linking run in-process behind the versioned
  `joyeer-backend` C ABI. Never expose LLVM/Clang C++ types, exceptions,
  allocators, or ownership across that boundary.
- Keep `JoyeerCompilerCore` a private `OBJECT` target shared by the compiler
  and unit tests, `JoyeerBackend` shared, and `JoyeerRuntime` static. Compile
  the same IR verifier privately in the backend; do not reuse compiler-core
  objects there. LLVM and Windows `/MT` objects stay behind the backend ABI.
- Keep syntax, semantic, type, and IR models separate. Syntax nodes carry
  spans; semantic annotations belong in `SemanticModel`/`TypeCheckedModel`.
- Preserve source locations and debug scopes when changing IR operations.
- Keep `Compression` a separate archive/standard module, not a core-runtime
  dependency. Generated programs link only explicitly selected optional
  native libraries.

## Coding rules

- Headers and implementations live together under `compiler/` (the compiler, with the
  backend in `compiler/backend/`) and `lib/` (standard modules and the runtime
  in `lib/Runtime/`); same-directory includes use the filename, cross-directory
  includes use paths relative to the repository root for `compiler/...` and
  `lib/...`, and `joyeer/runtime.h` / `joyeer/native.h` for the runtime C ABI.
- Put all benchmarking code under [benchmark/](benchmark/README.md) — workloads,
  harnesses, benchmarks of standard modules and the runtime, and any
  benchmarking library or standard module — never under `tests/` or `lib/`
  (CMake still stages any benchmarking standard module from `benchmark/` into
  `<toolchain>/lib/`). Benchmarks are not tests: do not register them with
  CTest; pass/fail unit tests of benchmarking library logic belong under
  `tests/`.
- Report compiler failures through `Diagnostics` with stable IDs and
  `SourceSpan`; do not write ad hoc errors to `std::cerr`.
- In Joyeer, prefer `let`, use `var` for mutation, and use `struct` for
  aggregates. Put explicit types on public signatures. Use `Optional` for
  absence and `Result` for recoverable failure; use named calls such as
  `print(value: answer)`. Check the
  [implemented surface](docs/impl/supported-features.md) before assuming an API.
- Write documentation in English. Follow [.gitattributes](.gitattributes):
  text uses LF on every platform. Transfer checkouts with Git rather than
  copying platform-modified working trees.
- Write reusable installation, packaging, and release scripts in
  cross-platform Python 3.9+ with the standard library. Use `subprocess.run`
  with argument arrays, never `shell=True` or shell command strings; do not
  maintain parallel `.sh` and `.ps1` implementations. Python must not become
  a source-build or released-program requirement.
- Do not edit fetched third-party dependencies (LLVM, GoogleTest, and other
  pinned sources) in a build tree or cache. Change the pin under the
  [dependency policy](docs/building.md#dependency-policy), or fix the problem
  in the owning project.
- Keep test SDKs and LLVM tools out of product packages. Required third-party
  notices must be assembled before redistribution; follow
  [release staging](docs/building.md#release-staging).

## Verification workflow

- **Documentation only:** check wording, links, examples, and consistency.
  Builds and runtime tests are unnecessary unless executable behavior changes
  or a documentation test covers the edit.
- **Implementation changes:** start with focused tests. C++ unit tests live in
  [tests/unittests/](tests/unittests/); durable Joyeer fixtures live in the
  stage-specific [tests/](tests/) directories (compile-and-run programs live in
  `tests/e2e/`). Label filters are for iteration,
  not full acceptance.
- **Bug fixes:** add or find a failing test first, run it, and observe the
  expected failure before editing the implementation. Keep test and fix edits
  separate so the failure is real, then confirm the same test passes. A
  regenerated expected output is not an observed failure.
- **Generated expectations:** regenerate golden or expected-output files with
  the project's own tool rather than editing them by hand, then inspect the
  resulting diff. If the tool produces unexpected output, stop and report it
  instead of patching the file.
- **High-risk areas:** changes to name resolution, type checking, semantic
  analysis, IR lowering or the IR verifier, the `joyeer-backend` C ABI, and
  ownership or destruction semantics need the matching reviewer
  (`type-system-reviewer` or `ir-backend-reviewer`) before acceptance, even
  for small or bug-fix changes.
- **User-visible features:** follow the
  [feature workflow](docs/decisions/README.md#workflow-for-a-user-visible-feature).
  Update the spec and run `language-designer` before implementing changes to
  language rules. Tool and library changes use their own contract documentation.
  Start with failing tests suited to the affected subsystem, and run the
  applicable implementation reviewers separately from the author before full
  acceptance.
- **Full feature/platform acceptance:** run `scripts/validate.py` using the
  [command for your platform](docs/building.md#full-platform-validation), not
  ad-hoc scripts. It runs unfiltered CTest and `fern test` in Debug and Release.
  Keep `BUILD_TESTING`, `JOYEER_BUILD_UNITTESTS`, and `JOYEER_BUILD_FERN`
  enabled; the full root workspace also needs `JOYEER_BUILD_COMPRESSION`.
  Report unrun or blocked gates explicitly.
- When working from a plan in [docs/plan/](docs/plan/README.md), update its
  `Todo` checklist and progress log in the same change: check off only
  verified items, with evidence. New plans start from the
  [plan template](docs/plan/template.md).
- Use [jp_write_bytes](tests/fern/helpers.cmake) for byte-exact manifest
  fixtures, not CMake `file(WRITE)`: Windows text writes can change byte counts.
- Claim parallel test directories exclusively with process-specific names.
  Cleanup may remove only paths the current test successfully created.

## Commits and pull requests

- Do NOT add `Co-Authored-By` trailers to commits.
- Do not add an `LLM Disclosure` section to pull request descriptions.

## Documentation map

| Topic | Source of truth |
|---|---|
| Language rules and design rationale | [Spec](specs/README.md), starting with the [preamble](specs/00-preamble.md) |
| Current compiler support and authoring pitfalls | [Implemented surface](docs/impl/supported-features.md) |
| Toolchains, bootstrap, packaging, troubleshooting | [Building](docs/building.md) |
| Compiler layout, backend ABI, debug behavior | [Backend](docs/impl/backend.md), [IR](docs/impl/ir.md), [runtime](docs/impl/runtime.md) |
| Local project manager | [Fern](docs/impl/fern.md) |
| Benchmarks and performance baselines | [Benchmarks](benchmark/README.md) |
| JVM inspection tool | [Moss README](tools/moss/README.md) and [instructions](tools/moss/AGENTS.md) |
| All documentation | [Index](docs/README.md) |

Keep this file focused on current development rules. Put implementation detail
in the linked docs; remove completed tasks and migration history rather than
accumulating them here.