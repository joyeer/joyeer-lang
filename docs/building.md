# Building Joyeer

Run these commands from the repository root. For language usage, see the
[README](../README.md); for compiler internals, see [Backend](impl/backend.md).

## Source-build prerequisites

Make CMake 3.20+, Ninja, Git, a C++20 host compiler, and an **LLVM 22.1.8
development SDK** available on the build host. You can set them up yourself
or explicitly ask an agent to [provision them](#dependency-policy) on the
machine or VM where the build will run.

| Platform | Additional requirements |
|---|---|
| Windows | Visual Studio Desktop development with C++, MSVC, Windows SDK, and DIA SDK |
| Linux | libc development files and startup objects; LLVM, LLD, and Clang development libraries from the same SDK |
| macOS ARM64 | Xcode Command Line Tools, a compatible macOS SDK, and matching LLVM/LLD development packages |

Intel and universal macOS builds are not supported. The `System` file bindings use
the native ARM64 filesystem ABI.

On Windows, use the full `clang+llvm-22.1.8-x86_64-pc-windows-msvc.tar.xz`
or `clang+llvm-22.1.8-aarch64-pc-windows-msvc.tar.xz` archive, not the
tool-only installer. LLVM/LLD libraries must use the static MSVC runtime
(`/MT`), and the DIA SDK must include libraries for the target architecture.
Build from an x64- or ARM64-targeting Visual Studio Developer shell.
The preset does not switch the shell's target; non-MSVC compilers are rejected.

Set `LLVM_HOME` to the SDK root, or pass `-DJOYEER_LLVM_ROOT=<sdk>` when
configuring. macOS also discovers Homebrew LLVM/LLD packages automatically.
See [troubleshooting](#troubleshooting) for SDK compatibility and discovery.

### Dependency policy

Toolchain provisioning is separate from building. Configure, build, and
validation commands use the existing toolchain; they do not install or
upgrade host tools. A request to build or test does not authorize
installation.

On explicit request, an agent may provision the prerequisites on the
developer-approved machine or VM if it has access and permission. It should
reuse compatible installations, use official installers or trusted package
sources, and verify versions, architecture, and development SDK contents
from the shell that will run the build. Stop for any required approval
that the agent cannot grant, such as an interactive elevation or license
prompt. Do not silently substitute a different SDK version or a tool-only
distribution.

CMake may acquire pinned project dependencies as needed: LibXml2 2.14.5
on Windows, GoogleTest 1.15.2 for unit tests, miniz 3.1.0 for the
optional [Compression](impl/compression.md) module, and `sokol` (pinned commit)
for the optional [UI](impl/ui.md) module (`-DJOYEER_BUILD_UI=ON`, Windows in
M0). First-time dependency population requires network access.

Python is not required for source builds or compiled programs. The optional
installer and full-platform validator below require Python 3.9+.

## Configure, build, and test

Choose a native preset:

| Host | Debug | Release |
|---|---|---|
| Windows x64 | `x64-debug` | `x64-release` |
| Windows ARM64 | `arm64-debug` | `arm64-release` |
| Linux x86-64 / AArch64 | `linux-debug` | `linux-release` |
| macOS | `macos-debug` | `macos-release` |

For example, with `LLVM_HOME` set, Windows x64 uses:

```text
cmake --preset x64-debug
cmake --build --preset x64-debug
ctest --preset x64-debug
```

Replace `x64-debug` in all three commands with your preset. Builds go under
`out/build/<preset>/`, with executables in `bin/`. Keep separate build trees
for each architecture; in-source builds are not supported.

Use the default build, not just `--target joyeer`: the compiler alone does
not stage the runtime archive under `bin/lib/`, where the compiler looks for
it when linking programs. Unit tests, fern, and Compression are enabled by
default. Keep them enabled for acceptance;
filtered CTest runs are only for focused iteration.

Linux runtime tests use the SDK's `llvm-nm`; on AArch64 they also use
`llvm-objdump` to distinguish C startup imports from program references.

For generated Linux programs, the raw `System` syscall path requires Linux 4.11
or newer for [`statx`](https://man7.org/linux/man-pages/man2/statx.2.html#HISTORY).
This is a syscall floor, not validation of a distribution running that kernel.
There is no glibc `statx` wrapper dependency. The minimum glibc for a linked
program follows the startup objects and libraries in its link environment.
For example, the Ubuntu 26.04 ARM64 link imports `__libc_start_main@GLIBC_2.34`;
[AArch64 programs linked and run against glibc 2.31](decisions/0016-thread-primitives.md#gating-and-the-link)
use the matching older startup and, when needed, `libpthread.so.0`. This is not
a glibc compatibility promise for the compiler or third-party native libraries.

The Debug presets also set `JOYEER_BACKEND_TEST_HOOKS=ON`: the backend verifies
the optimized module again and accepts a test fault injection. It is off by
default and in the Release presets, which build the packages; never enable it
for a package. A local Debug installation carries it, as a developer build.
Configuring without a preset leaves it off, so add `-DJOYEER_BACKEND_TEST_HOOKS=ON`
to run `E2EOptimizedDebugInfoIsVerified`.

### Full platform validation

For feature or platform acceptance, use the shared validator:

```text
python3 scripts/validate.py --llvm-root <sdk>
```

Use `python` instead of `python3` on Windows. The validator builds and runs
unfiltered CTest and the root workspace's `fern test` in **Debug and Release**.
Keep `BUILD_TESTING`, `JOYEER_BUILD_UNITTESTS`, `JOYEER_BUILD_FERN`, and
`JOYEER_BUILD_COMPRESSION` enabled; the validator also enables
`JOYEER_BACKEND_TEST_HOOKS`. `--no-compression` covers only library
modules, not the full workspace.

Use `--report FILE` to save results, `--no-retry` to disable failed-test
reruns, and `--help` for other options. Validate each native architecture
separately; one platform's results do not establish another's acceptance.

For new language regressions, cite the most specific applicable spec section
with a `// spec: 04-memory.md §4.2` comment. Run `python3 scripts/spec-coverage.py`
(`python` on Windows) to list numbered sections with no explicit citations.
The report rejects invalid citations; a citation records traceability, not
proof that every case in a section is covered.

For local sanitizer checks, configure a separate Debug build tree with
`-DJOYEER_SANITIZE_HOST=ON`. This instruments the C++ compiler, backend, and
C++ test drivers with MSVC AddressSanitizer or GCC/Clang ASan and UBSan.
It does not instrument the Joyeer-emitted runtime archive, generated
programs, or dependencies already built into the LLVM SDK. Use the existing
host toolchain's sanitizer runtime; do not redistribute these builds.

On native Linux or macOS ARM64, add `-DJOYEER_SANITIZE_RUNTIME=ON` in a
separate build with `BUILD_TESTING` and `JOYEER_BUILD_UNITTESTS` enabled and
the SDK's `llvm-nm` available. Linux supports GCC and Clang. On macOS, use
the LLVM SDK's Clang and matching `compiler-rt` for the C probe
(`-DCMAKE_C_COMPILER=<llvm-root>/bin/clang` in a fresh build tree).
AppleClang's ASan runtime is not compatible with this instrumentation.

```text
cmake --build <sanitizer-build> --target RuntimeAsanProbe
ctest --test-dir <sanitizer-build> -R '^RuntimeAddressSanitizer[.]' --no-tests=error --output-on-failure
```

The probe links a test-only archive. It checks valid reads and formatting
and requires ASan reports for a one-byte overread and a two-byte formatting
write into a one-byte buffer.
Only the test build's explicit `--emit-asan-runtime-object` operation
enables instrumentation. The object must have a core root definition and
may not contain non-core definitions from dependencies. Ordinary object
and executable emission are unchanged. The probe uses C heap buffers;
ASan does not automatically track logical bounds within the runtime's
custom allocator. Instrumenting arbitrary generated programs and Windows
runtime objects is outside this test suite. The host and runtime options
are independent and can be enabled together.

### Fern bootstrap and acceptance

The default build bootstraps fern with the new compiler; no installed fern
is needed. Debug uses `-O0 -gfull`, Release uses `-O2 -g0`. On macOS, Debug
falls back to `-g0` if `dsymutil` is unavailable. Debug PDB/dSYM sidecars,
when produced, are tracked build outputs.

Subsequent macOS native Debug builds run by fern pass `-gauto`, so they
follow the selected compiler's `dsymutil` configuration. Explicit `-gfull`
requests still require `dsymutil` for native executable output.
To verify a macOS configuration without it, pass
`--define JOYEER_DSYMUTIL_EXECUTABLE=` to `scripts/validate.py` in a separate
validation checkout. Tests that require a dSYM are not registered there;
the explicit missing-tool diagnostic and ordinary native workflows still run.

For the native-link and Fern acceptance handoff on a Mac ARM64, run from
the checkout of the commit being validated:

```bash
python3 scripts/validate-macos.py --llvm-root "$(brew --prefix llvm)" --sdk macosx26.5
```

Use your installed LLVM 22.1.8 SDK path if it is not managed by Homebrew;
`--lld-dir` can select an existing separate LLD CMake package. Use
`--sdk macosx` if the active SDK is compatible. The script runs the focused
native-link tests, the full Debug and Release validator, the focused Fern
tests, and a separate Debug build with dSYM generation disabled. It prints
the directory with the two isolated checkouts, reports, and provenance.
It validates committed `HEAD` without changing the source checkout or
marking plans complete.

The [fern gates](../tests/fern/CMakeLists.txt) cover bootstrap regeneration,
self-build, workspaces, and relocated installs. They require `BUILD_TESTING`
and `JOYEER_BUILD_FERN`, independently of the C++ unit-test option.
`-DJOYEER_BUILD_FERN=OFF` disables bootstrap and these gates.

### Toolchain library layout

The compiler and fern sit beside `lib/`, which contains `JoyeerRuntime.lib` or
`libJoyeerRuntime.a`, `index.toml`, and the source modules `Foundation`, `System`,
and optional `Compression`. Development builds stage this layout under `bin/`;
the `JoyeerRuntime` and `StandardLibrary` install components install the
archive and the modules/index separately. Fern reads the index beside the
compiler it selects. See [fern discovery](impl/fern.md#2-commands-and-selection)
and the [compiler CLI](impl/backend.md#2-cli) for their respective overrides.

On 2026-11-28 at `a362c88`, Windows ARM64 and Linux AArch64 (Ubuntu 26.04.1
under WSL2), both with LLVM/LLD 22.1.8, passed unfiltered `scripts/validate.py`
in Debug and Release without retries. Per configuration, Windows passed
2260/2260 CTests and Linux passed 2235/2235; both passed all 7 root `fern test`
targets. Each run included `Fern.Installed` (component inventories and relocated
fern workflows) and `InstalledCompilerNativeHello`. See the
[x86-64 results](decisions/0031-equatable.md#platform-validation) and
[macOS ARM64 relocation results](impl/fern.md#macos-arm64-toolchain-validation).
These layout gates do not establish standalone distributable packaging.

The earlier x86-64 runs at `5d75dad` report complete-suite totals. That
[revision registered `Fern.HostFailures` and `Fern.Installed`](https://github.com/joyeer-lang/joyeer/blob/5d75dadece5e904aec2b2338117d59156487d3b4/tests/fern/CMakeLists.txt#L102-L104)
on both platforms, but the available records have no per-case logs.
`DebugInstallerRelocatesStandardLibrary` was added later at `9dd339d` and
is not covered by those runs.

## Local Debug installation

After building a native Debug preset:

```powershell
python .\scripts\install-debug.py
```

On macOS or Linux:

```bash
python3 scripts/install-debug.py
```

The [installer](../scripts/install-debug.py) requires Python 3.9+ and CMake.
It selects the native Debug preset, installs the toolchain and its bundled
standard modules into `~/.joyeer/bin`, updates
the user PATH or shell profile, and installs the [Joyeer agent skill](../skills/README.md).
**Open a new terminal or restart your IDE afterward.**

- Use `--build-dir` for a different existing Debug build and `--install-dir`
  for a different binary destination.
- Use `--skip-path-update` to leave PATH and shell profiles untouched; it is
  required for unsupported shells.
- Use `--skip-skill-install` to omit the skill or `--skill-dir` to choose
  its destination. See [skill installation](../skills/README.md#install-for-a-local-agent)
  before using `--force` to overwrite local skill edits.

The installer does not configure or build Joyeer, and does not fall back to
another architecture or Release build. Close running tools/debuggers before
reinstalling; rerun the same command after rebuilding.

Native compilation still needs the platform SDK and system libraries.
Self-contained backends do not require an external LLVM installation;
Homebrew-backed macOS installs retain the dependencies described below.

## Release staging

**Local staging is not a redistributable release.** Audit native dependencies
and their actual redistribution terms before distributing a package.

Use your platform's Release preset, with `LLVM_HOME` set:

```text
cmake --preset <release-preset> -DINSTALL_GTEST=OFF -DJOYEER_BACKEND_TEST_HOOKS=OFF -DJOYEER_SANITIZE_HOST=OFF -DJOYEER_SANITIZE_RUNTIME=OFF
cmake --build --preset <release-preset>
ctest --preset <release-preset>
python3 scripts/stage_release.py --build-dir out/build/<release-preset> --notice-dir <reviewed-notices> --output-dir <new-stage>
```

`INSTALL_GTEST=OFF` excludes GoogleTest from installation, not testing.
Use `python` on Windows. The stage must not exist, and its parent must
already exist. The script installs only the selected product components,
not the SDK or test tools; it refuses test-hook and sanitizer builds.

- `JoyeerRuntime` installs the compiler and backend at the prefix, the static
  runtime archive under `<prefix>/lib/`, and the Joyeer license.
- `PRODUCT` installs fern and its `fern-package-transport` companion.
  `Moss` installs moss when enabled.
- `StandardLibrary` installs standard modules, including Compression when enabled.
- `NativeDevelopment` provides optional C adapter headers and must be selected
  explicitly.

Keep the compiler, backend, and runtime in this layout, with matching architectures.
The concurrency, enum-role and collections preludes (`lib/Runtime/{concurrency,roles,collections}.joyeer`)
are embedded in that compiler and aren't installed as separate source files.

Collect the exact notice files from the build's SDKs and dependencies in
`--notice-dir`: `LLVM.txt`, `LLD.txt`, `Platform.txt`, plus `LibXml2.txt`
on Windows or `Clang.txt` on Linux. `Platform.txt` records the SDK and
support-library audit; add any other required notices as separate `.txt`
files. The script copies them verbatim and rejects both missing and unexpected
files before writing the sorted relative-path inventory with each file's size
and SHA-256. It does not infer a license
from a binary, supply missing legal text, or certify redistribution.
Compression already carries the miniz notice in its module package.
An interrupted or failed stage is not a publishable package; use a new
destination on retry.

On macOS, add `--macos-dylibs <reviewed-dylibs.json>` if the build uses shared
non-system libraries. The JSON array must contain one object per required
library, for example:

```json
[
  {
    "path": "/absolute/path/to/libExample.dylib",
    "sha256": "<64 lowercase hex digits of the original library>",
    "notice": "Example.txt"
  }
]
```

Give the transitive closure, not just the libraries linked directly by the
backend. The script checks the hashes and matching notice filenames, rejects
missing, ambiguous, or unused libraries, and copies only the reviewed ARM64
dylibs to `lib/`. It removes the original Mach-O runpaths, rewrites non-system
references to `@loader_path`, and ad-hoc signs modified images. It uses the
installed platform tools (`lipo`, `otool`, `install_name_tool`, and `codesign`);
no SDK tools are staged. This does not sign a package for distribution or
remove the compatible platform SDK prerequisite for native compilation.

`Fern.Installed` verifies separate components, the combined inventory
(including Moss and Compression when enabled), and relocation to a path
with spaces and Unicode. Inspect the staged dependencies separately with
`llvm-readobj --coff-imports` on Windows, `readelf -d` on Linux, or
`otool -L` on macOS, and verify any transitive SDK dependencies on the
intended deployment host.

On Linux AArch64 under WSL2, an LLVM/LLD 22.1.8 production Release build
staged 42 files and ran the relocated compiler, fern, and Moss. The
backend still needed the SDK's shared `libLLVM.so.22.1`, zlib, and zstd
in addition to the system runtime; this is relocation evidence on the
build host, not a standalone distribution.

On 2026-11-29, two separate Linux AArch64 stages from that build produced
identical 42-file inventories and passed the relocated native smoke check
again. With the new Linux package transport, two further production stages
produced identical 44-file inventories; the relocated toolchain acquired a
fixture over loopback HTTPS and then built from it offline. On Windows ARM64,
LLVM/LLD 22.1.8 and MSVC 14.52.37025 produced
identical inventories from two independent stages of one Release build
with backend test hooks and sanitizers disabled. The relocated compiler,
fern, and Moss ran from a path with spaces. PE import inspection found only
the packaged backend and Windows system DLLs; there was no external LLVM
or MSVC runtime DLL dependency. These are product and relocation checks
on the build hosts, not legal clearance or coverage of other platforms.

The Windows ARM64 NTFS update based on `d2777bd` produced two identical
48-file inventories (SHA-256
`83460eb75007e33238b79ffeb508eef2df9c264515353c147ee090ddaae44be6`).
The five PE images imported only Windows system
DLLs or the staged `joyeer-backend.dll`; the transport did not import an
external C runtime. From the relocated stage, Fern acquired an exact Git
commit and a registry package over loopback HTTPS, then built and ran both
offline without further requests. A COFF
reproduction archive from the relocated compiler contained its staged
`JoyeerRuntime.lib`, MSVC 14.52.37025 `libcmt.lib`, and Windows SDK
10.0.28000.0 ARM64 `kernel32.lib`, `ws2_32.lib`, `ntdll.lib`, and
`advapi32.lib`. The SDK and HTTPS clients were host inputs, not staged
products. This audit does not establish any redistribution permission.

On Ubuntu 24.04.5 AArch64 under QEMU, a separate production build of the
working tree based on `3f56094f` passed all 2300 CTests with backend test
hooks and sanitizers disabled. The audit recorded the backend's static
Clang and LLD link inputs, the glibc and GCC startup inputs used to link a new
program, and the staged ELF loader closure. The compiler loaded its
backend from the relocated stage, but the backend still needed the
host's LLVM shared library and its transitive dependencies, including
libffi, libedit, Z3, libxml2, ncurses, ICU, and liblzma. Git and curl
remained host prerequisites for HTTPS acquisition, not staged products.
Two stages with exact installed package notices produced identical
64-file inventories (SHA-256
`1ffe531eab4c4feed34cead5f483361dba4f2b475e34aff1b224de959efce2c2`).
From a relocated path containing spaces and non-ASCII characters, the
compiler linked and ran a Foundation program, Moss ran, and Fern
acquired a fixture over HTTPS and ran it offline. This is a technical
audit of this Linux build, not a standalone distribution or approval
to redistribute it.

On 2026-11-29, a native macOS ARM64 production Release using SDK 26.5 and
Homebrew LLVM/LLD 22.1.8 staged the five non-system dylibs in the backend's
closure: LLD Mach-O, LLD Common, LLVM, Z3 4.16.0, and zstd 1.5.7. Two stages
from the build produced identical 52-file inventories (SHA-256
`b2a48eebedd3fbf7a5fa29327b276a439e8a8231d80d4d927e8741b25aa19977`).
The relocated toolchain ran fern, the compiler, and Moss, and fetched a
test package over HTTPS before building it offline. `otool` and the dyld
loader trace confirmed that the relocated compiler did not load from
Homebrew. The stage contains the exact installed LLVM, LLD, Z3, and zstd
notice files. An SDK audit matched the bytes of 40 macOS 26.5 SDK stubs
and the staged runtime archive in the linker reproduction of a relocated
build. The SDK and `dsymutil` are host prerequisites, not shipped files;
distribution review remains separate.

**Shared SDK limitation:** ordinary CMake installs and the local Debug
installer do not bundle or relocate the backend's shared dependencies;
`LLVM_HOME` only selects the build SDK. On Linux, Release staging still
requires a suitable static SDK or separate dependency bundling for a
standalone package. On macOS, use the audited Release staging option above
and check the staged compiler, backend, and bundled closure with `otool -L`.
Generated Joyeer programs do not inherit LLVM/LLD dependencies.

## Troubleshooting

- **CMake fails after moving a checkout:** configure a new build tree; cached
  source paths refer to the old location.
- **LLVM/LLD packages are missing:** use development libraries, not a tool-only
  installer. Set `JOYEER_LLVM_ROOT`, or `LLVM_DIR`/`LLD_DIR`/`Clang_DIR` for a
  nonstandard layout. Linux needs `clangDriver` as well as `lldELF`.
- **Windows compiler or SDK errors:** use a matching Visual Studio Developer
  shell and verify `cl`, the C++ workload, Windows SDK, and LLVM architecture.
  Packaged compilers also need MSVC Build Tools and a Windows SDK to link.
- **Dependency fetch fails:** restore Git/network access or provide the
  dependency through CMake's normal dependency cache.
- **macOS TAPI errors involving `arm64e.x1`:** LLVM/LLD 22.1.8 cannot read the
  tested macOS 27.0/27.2 SDKs. Select an installed compatible SDK (26.5 was
  validated) using `CMAKE_OSX_SYSROOT`, `CMAKE_OSX_DEPLOYMENT_TARGET`,
  `JOYEER_MACOS_SDK_PATH`, `JOYEER_MACOS_SDK_VERSION`, and
  `JOYEER_MACOS_DEPLOYMENT_TARGET` consistently.
- **macOS debug output fails:** `-gfull` requires `dsymutil`; use `-g0` when
  it is unavailable. Check the active SDK with `xcrun --sdk macosx --show-sdk-path`.
- **Linux reports `invalid linker name ... '-fuse-ld=lld'`:** put the SDK's
  `bin` directory on PATH. The in-process Clang Driver checks for `ld.lld`
  even though it never launches it; the validator sets this PATH when needed.
- **Linux startup objects or libc are missing:** install the distribution's
  libc and GCC runtime development packages; embedded LLD does not replace them.
