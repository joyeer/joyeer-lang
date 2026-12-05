---
name: joyeer
description: Write, compile, run, and debug Joyeer programs. Use when a task involves .joyeer source files, Joyeer syntax, ownership, generics, protocols, standard modules (Foundation, System, Benchmark, Compression, UI), fern projects, or compiler diagnostics. This skill is for using the language, not implementing its C++ compiler.
---

# Joyeer programming

Use the Joyeer compiler as the feedback loop. Follow the documented supported
surface rather than inferring unimplemented draft-spec features. This skill
describes the current native implementation and is self-contained for installed
distributions.

## Before writing code

1. Read [supported features](references/supported-features.md) and
   [CLI usage](references/cli.md). Check the selected compiler's provenance
   against the skill's source or release. The compiler itself does **not**
   implement `--version` or `--help` (`fern` does); do not invent a compiler
   version check.
2. Read the relevant parts of the
   [language guide](references/language-guide.md). All reference paths are
   relative to this skill directory, not the user's working directory.
3. Locate the installed `joyeer` (and optionally `fern`) executable, or use
   the project's explicitly configured compiler path. If unavailable, report
   that prerequisite; do not download tools, modify PATH, or build the compiler
   without authorization.
4. Identify unsupported requirements before coding. Explain the limitation and
   use a supported alternative where it preserves the requested behavior.
   Do not silently replace the requested implementation with a different language.

## Write idiomatic Joyeer

- Prefer `let`; use `var` for mutation. Put executable work in functions and
  use `func main()` or `func main(args: [String]): Int` for native programs.
- Write explicit parameter and result types on functions and methods; result
  types follow `:`, not `->`. Calls use mandatory argument labels such as
  `print(value: answer)` (except positional calls through function values,
  omitted defaulted parameters, and trailing `@collect` blocks).
- Always qualify fields inside methods as `self.field`; there is no implicit
  `self`. Use `for x in` (over arrays, `String` bytes, `a..<b`, `a...b`),
  compound assignments (`+=`, `-=`, ...), string interpolation `"\(expr)"`,
  numeric casts (`as`, `&as`, `as?`), default parameter values, and `??`
  coalescing where they clarify the code.
- Respect `borrowing`, `inout`, `consuming`, and `initializing` access:
  - `&` is mandatory on `inout`/`initializing` arguments, `mutating` receivers,
    and mutable field/subscript projections — never on ordinary local
    reassignment (`x = x + 1`).
  - `consume` is mandatory on **place expressions** passed to `consuming`
    parameters or `consuming` receivers (`consume text`), and omitted on
    **rvalue temporaries** (literals, constructors, call results).
  - Do not remove required `&` or `consume` markers merely to hide a diagnostic.
- Use exhaustive `match` for enums and when handling errors at a CLI boundary.
  Inside compatible `Result`/`Optional` functions, postfix `?` propagates
  failure with cleanup and `??` supplies a fallback or diverging exit
  (`return`, `fatalError`); never replace failure with an apparent success.
- Use `struct` for aggregates and `extension X: Equatable {}` for derived
  structural equality. Generic `struct`s, `enum`s, same-module extensions,
  `protocol`s, and generic top-level functions are supported; generic methods,
  closures, classes, and tuples are not.
- Standard modules shipped with the toolchain (`Foundation`, `System`,
  `Benchmark`, plus optional `Compression` and Windows-only `UI`) are brought
  in with file-local `import <Module>`. For multi-file programs, use `fern`
  or named explicit source-file sets (`--module-name` / `--module-source`);
  folders do not define modules and the compiler never discovers sibling files.
- Consult the [tested examples](examples/README.md) and the
  [language guide](references/language-guide.md) for concrete spellings.

## Compile, run, and repair

1. Validate single-file source with `joyeer source.joyeer`, or a `fern`
   project with `fern check`. Validation checks and lowers the program without
   executing it.
2. Build with `joyeer -o output.exe source.joyeer` (Windows) or `-o output`
   (Linux/macOS), or `fern build` / `fern run`. Use a dedicated output
   directory; never overwrite source or unrelated files.
3. Run the output only after a zero compiler exit status, using the required
   working directory and inputs. Check exit status and actual output against
   the task, including failure and boundary cases.
4. Read the compiler's complete diagnostic, including stable ID, location,
   notes, help, and fix-its. Fix the root cause, then compile and run again.
5. Distinguish language errors from missing platform SDKs and other environment
   failures. Report blocked execution accurately; frontend validation or emitted
   LLVM text alone is not proof that a native program works.

Use the agent's existing file and process tools with their normal permission
checks. No product-specific tool names, hooks, elevated permissions, network
access, or helper scripts are required by this skill.
