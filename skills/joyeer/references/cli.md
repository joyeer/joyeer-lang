# Using the current Joyeer CLI

## Locate the compiler

Use an installed `joyeer` on PATH or an explicitly configured absolute path.
In PowerShell, `Get-Command joyeer` shows the selected executable. If several
builds are available, select one intentionally and report which was used.
Do not modify PATH or install another compiler without permission.

`joyeer` itself does not support `--version` or `--help` (invoking it without
an input prints usage/error output). The separate project tool `fern` does
support `fern --help` and `fern --version` (`fern 0.1.0`).

## Compiler commands

These commands assume `source.joyeer` is in the current working directory.
Choose a new output path and create its parent directory first.

| Purpose | Command |
|---|---|
| Check and lower, without execution | `joyeer source.joyeer` |
| Write textual LLVM IR | `joyeer --emit-llvm output.ll source.joyeer` |
| Build a Windows executable | `joyeer -o output.exe source.joyeer` |
| Build a Linux/macOS executable | `joyeer -o output source.joyeer` |
| Native debugging | `joyeer -O0 -gfull -o output.exe source.joyeer` |
| Report monomorphized generic instances | `joyeer --report-instantiations source.joyeer` |

Run the built executable separately (`.\output.exe` on Windows, `./output` on
Linux/macOS) only after a zero compiler exit status. For a compiler path
containing spaces in PowerShell, use the call operator:

```powershell
& "C:\path with spaces\joyeer.exe" -o output.exe source.joyeer
```

Use `--` to end option parsing (e.g. `joyeer -o output.exe -- -input.joyeer`).
Native output requires one root `func main()` (returning `Void`) or
`func main(args: [String]): Int` (returning `0..255`).

## Named compilation units

A module is a named explicit set of source files, not a directory. Standard
modules staged beside the compiler (`Foundation`, `System`, `Benchmark`, and
optional `Compression`/`UI`) resolve automatically on `import` without needing
`--module-source`. For your own multi-file or multi-module programs:

```text
joyeer --module-name acme.app root1.joyeer nested\root2.joyeer \
  --module-source acme.config=path\config.joyeer \
  --module-source acme.config=other\parser.joyeer -o app.exe
```

- Repeating `--module-source name=file` adds files to one dependency module.
- Complete dot-qualified names are opaque logical identities (no parent/child
  hierarchy).
- The compiler never discovers files, adds siblings, or reads manifests.
- All supplied files are canonicalized, sorted, and checked for physical
  duplicates before compilation.
- Removed `--module-root` and `--module` flags report migration errors.

## Compiler options

| Option | Behavior |
|---|---|
| `--module-name <name>` | Name the root compilation unit; requires positional root files |
| `--module-source <name>=<file>` | Add a file to a dependency unit; repeatable; requires named mode |
| `-O0`, `-O1`, `-O2`, `-O3` | Native optimization level; default `-O2` |
| `-g0` | Disable debug information; default |
| `-g`, `-gline-tables-only` | Enable source line tables in the platform format |
| `-gfull` | Add source variables and physical type metadata |
| `-gauto` | Enable full debug info where supported on the host |
| `-gdwarf` | Select DWARF line tables |
| `-gcodeview` | Select Windows CodeView; Windows only |
| `--emit-llvm <file>` | Write pre-optimization textual LLVM IR |
| `--report-instantiations` | Print monomorphized generic instances and IR instruction counts |

Prefer `-O0 -gfull` when investigating source behavior.

## Local projects with `fern`

`fern 0.1.0` is the Joyeer-written module and workspace manager.

Each `project.toml` uses schema 1 and exactly one `[module]`:

```toml
schema-version = 1

[module]
name = "example.app"
kind = "bin"          # "source", "bin", or "test"
output = "example"    # required for "bin" and "test"; forbidden for "source"
sources = ["src/main.joyeer"]
dependencies = ["Foundation", "System"]
# Optional local source module directories:
# path-dependencies = ["../shared"]
```

A workspace uses schema 1 (`workspace.toml`) with explicit member directories
(nested workspaces up to depth 8, total 256 modules):

```toml
schema-version = 1

[workspace]
members = [".", "core", "tests"]
```

### `fern` commands

| Command | Behavior |
|---|---|
| `fern --help`, `fern --version` | Print help or version (no manifest or compiler required) |
| `fern init <dir> --name <mod>` | Create one module (`--kind bin\|source\|test`, `--output <name>`) |
| `fern check` | Check/lower selected modules without building executables |
| `fern build` | Build selected `bin` modules (`--release` for `-O2 -g0`; default Debug) |
| `fern run [-- args...]` | Build and run one selected `bin` module |
| `fern test [-- args...]` | Build and run selected `test` modules serially |
| `fern clean` | Remove recognized `bin`/`test` build generations (supported Linux/APFS) |
| `fern lock` | Resolve remote `git-dependencies` / `registry-dependencies` into `fern.lock` |

Common project flags:
- `--manifest-path <file>` (default `./project.toml`, no upward scan) **or**
  `--workspace <file>` (mutually exclusive).
- `--compiler <path>` (overrides `JOYEER_COMPILER`, beside-fern, and `PATH`).
- `--module <logical-name>` selects a single workspace member.
- `--release`, `--verbose`, `--offline`, `--frozen`.

Debug builds use `-O0 -gfull` (`-gauto` on macOS when `dsymutil` is absent);
Release builds use `-O2 -g0`. Outputs go to
`target/<profile>/<logical-module>/build-1`..`build-128`. Standard modules
listed in `<compiler-dir>/lib/index.toml` resolve automatically when listed in
`dependencies`.

Exit codes: `0` success, `1` manifest/build/host/nonzero-child failure, `2`
usage or selection error. Run only trusted projects: children inherit user
permissions, environment, and streams.

## Runtime and environment

Keep the compiler, backend shared library, standard modules under `lib/`, and
runtime archive from the same distribution together. Packaged compilation does
not require external LLVM, Clang, LLD, CMake, Ninja, or Python, though native
linking still uses host platform SDK libraries.

Relative `readFile(path:)` and `System` filesystem paths resolve against the
**running program's working directory**, not its source file.

## Diagnostics and validation

Check exit status and capture both stdout and stderr. Compiler diagnostics
include stable IDs, source locations, excerpts, notes, help, and fix-its.
Read all of them and fix the root cause while preserving ownership, bounds,
and arithmetic checks. If native execution is unavailable, report what was
validated and what remains blocked — frontend checks or `--emit-llvm` alone
do not prove a native executable runs correctly.
