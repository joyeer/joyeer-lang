# 0037: Fern cache inputs and publication

- Status: Linux, macOS, and Windows sealed-toolchain caches implemented; automatic discovery open
- Plan: [0001 P6](../plan/0001-package-manager.md#p6-rebuild-avoidance)

## Context

Fern invokes an independent compiler process for each selected module. A
cache can skip an invocation only when it represents the inputs the
compiler actually reads and the native output it actually produced. The
manifest graph alone omits compiler-discovered standard modules and native
inputs. File identities and timestamps alone are not content fingerprints.

## Proposed contract

- Use a versioned, length-framed SHA-256 input record. Include the command
  arguments, delivered source paths and bytes, manifest bytes, resolved
  edges, target, profile, native libraries and search results, and compiler,
  backend, runtime, standard-library and platform SDK identities. Preserve
  order where it affects the invocation. Unavailable or unstable input
  identity disables reuse rather than guessing. An independent build
  snapshot, or compiler evidence of the bytes it read, is needed before
  storing an entry; a second pathname read alone does not establish that.
- Start with whole-target artifacts, not incremental compilation or a
  cross-machine cache. A cache entry includes a complete file inventory and
  content digests for the executable and applicable debug artifacts.
  Missing, truncated, or mismatched entries do not run. An old generation
  never substitutes for a failed rebuild.
- Claim private sibling staging directories exclusively. Build and verify
  there before publishing a complete entry with a same-filesystem native
  operation; another writer of the same key can reuse a verified winner.
  Scope the host contract precisely: atomic visibility to readers is not a
  durability guarantee without flushing file data and directory metadata.
  `System.replaceFile` supplies only the same-filesystem namespace step.
  Implement and test the required durability separately on each host.
- `clean` removes only recognized owned outputs. It must walk from an
  open root and operate on child names relative to that root, rejecting
  symlinks, junctions, reparse points, and unknown entries. A lexical path
  test and a separate pathname deletion would permit a race. An active
  generation or publisher needs coordination before any deletion.

## Acceptance before enabling reuse

Use compiler-generated evidence for actual read inputs, including the
selected native provider. Verify simultaneous builds, invalidation of
each input class, corrupt cache entries, interrupted publication, and
non-link-following cleanup under renames. Do not enable the cache on a
host where the required native operations cannot establish the contract.

## Implemented input boundary

The [source input receipt](../impl/backend.md#2-cli) reports canonical paths
and the buffers actually parsed, including resolved standard-module source.
It does not cover the standard-library index or manifests, the loaded
compiler/backend/runtime, SDK/system startup inputs, linker-script
dependencies, named-library selection, dynamic loader inputs, or `dsymutil`.
The receipt alone is not a cache key. In particular, do not hash a guessed
`-L` candidate or infer the native input set from Fern's arguments alone.

On Linux AArch64, adding an earlier named-library candidate changed a linked
program's output from 42 to 91 without changing either the source receipt
or the original provider's bytes. The LLD reproduction archive recorded
the selected provider, but not the earlier failed lookup. On macOS, the
linker reproduction captured SDK stubs and the runtime archive, not the
compiler's loaded dylibs. Neither is sufficient evidence for automatic
reuse on an unsealed host.

The opt-in `--cache-toolchain` mode accepts an explicit sealed
toolchain identity from the caller. Its immutable environment is a
precondition: the identity names the compiler, backend/runtime, bundled
module index and manifest tree, and all SDK/linker/environment inputs (four
separate SHA-256 digests). A change in the contents **or in lookup behavior**
requires a new identity before building. Fern does not certify the seal and
does not reuse outputs by default. A caller unable to supply the identity
must build without this option.

Fern also fingerprints the working directory, normalized invocation, root
and dependency manifests, workspace manifests and lock, resolved graph,
explicit source bytes and explicit native libraries. The compiler's binary
source receipt is checked against the actual source digests before a
successful build is stored. Standard-module source reads are checked
against the sealed installation. Path rereads before publishing or using a
hit are additional change detection, not a simultaneous snapshot of a
changing workspace. Linux Debug information is embedded in the executable;
no sidecar is omitted.

Linux, macOS, and Windows NTFS supply handle-relative cleanup and single-file
publication with file and directory flushes under
[§18.2](../../specs/18-host.md#anchored-output-operations-provisional).
The no-replace form arbitrates competing publishers of one filename.
Fern's shared/exclusive project-directory lock coordinates cleanup with
cooperating builds and children. The Linux cache stores digest-keyed
executable data before atomically publishing its key-to-digest record. A
malformed record or missing or changed executable is a miss. Only a
successful build can replace the record; a failed rebuild never runs an
older artifact. On macOS, Fern flushes the executable and all dSYM file
objects before replacing a versioned per-key record with an explicit file
count. It restores the bundle into a fresh generation and verifies each
digest. Incomplete or malformed entries miss; macOS Debug without a dSYM
runs fresh and does not publish an entry. Windows uses the same inventory
protocol with an executable and its sibling PDB in Debug. The COFF debug
directory records the PDB's basename, not its original generation directory.
NTFS and APFS storage-fault validation are still open. See the
[ext4 block-replay evidence](../impl/fern.md#linux-ext4-storage-fault-recovery)
for the Linux recovery gate.
