# 0036: Fern remote package identity and lock policy

- Status: implemented on Linux, macOS, and Windows NTFS
- Plan: [0001 P7](../plan/0001-package-manager.md#p7-remote-packages)

## Context

Local path dependencies deliberately follow the live filesystem. A remote
dependency must instead select reproducible bytes, whether fetched today or
read from a cache later. The source module's logical name is still the name
used by the compiler; a registry package name or Git URL is not an import.

## Contract

- Use exact stable `MAJOR.MINOR.PATCH` registry versions in the first schema.
  No ranges, prereleases, build metadata, or floating `latest`. A registry
  identity includes its HTTPS origin, package name, and version. A Git
  identity includes its HTTPS URL, full commit object ID, and package
  subdirectory. Branch names, tags, abbreviated IDs, submodules, LFS
  resolution, and automatic URL rewrites are not supported.
- A registry version cannot be republished. Both sources record a
  SHA-256 digest in the lock: exact archive bytes for a registry package and
  a canonical source-tree digest for a Git package. For Git the digest covers
  bytewise-sorted portable paths and their file contents, independent of
  timestamps, filesystem metadata, and Git object packing. A changed digest
  for a locked identity is an integrity failure, never an update.
- One workspace-root lockfile records a schema version, exact source
  identities, digests, and resolved module edges in deterministic order.
  An unknown schema version fails rather than falling back to unlocked
  resolution. If two locked identities declare the same logical module,
  reject with both origins rather than selecting a winner. Local path
  dependencies retain their existing semantics and are not pinned by a lock.
- Default builds use a matching lock; changing the resolution requires an
  explicit lock update. Offline mode stops before network access and can
  resolve only from a matching lock and verified local contents. Frozen mode
  never changes the lock; it may fetch the exact locked bytes unless also
  offline. Missing or corrupt required content is an error. Neither mode
  accepts an invalid lock, a substituted package, or partial cache contents.
- Do not embed credentials in URLs, manifests, locks, caches, or diagnostics.
  An authenticated transport, when supported, must be configured explicitly
  for one origin; never forward credentials to another origin.
- Limit package paths to portable, relative UTF-8 names. Reject dot and
  parent components, absolute and drive/device paths, duplicate names or
  portable-name collisions, links, special files, and entries outside
  resource limits. Check before writing; write only underneath a freshly
  claimed staging root with anchored operations. Do not run package hooks or
  scripts to acquire content. The first format contains source-only modules,
  no native bindings, native libraries, or external path dependencies.
- Downloads, decoding, and verification happen in an exclusive staging area.
  Publish only after all checks pass. Use the same host contract for cache
  entry publication and lock replacement; readers see the previous complete
  state or the next complete state. A competing writer cannot rewrite an
  immutable identity with different bytes. An interrupted writer may leave
  private staging data, not a usable partial package or lock.

## Version 1 wire formats

Schema-1 project manifests retain their existing fields. `[module]` may add
`git-dependencies` and `registry-dependencies`, both arrays of ASCII strings.
The entries are pipe-separated; a literal `|` in a field is invalid:

- Git: `<https-url>|<commit>|<subdirectory>`. The full lowercase object ID
  has 40 hex digits for SHA-1 or 64 for SHA-256; `.` selects the repository
  root. Other subdirectories follow the package path rules below.
- Registry: `<https-origin>|<name>|<version>`. Names match
  `[a-z][a-z0-9-]{0,62}`. Versions have three decimal components without
  leading zeroes, except for zero itself; each is at most 2,147,483,647.
  Registry names neither alias nor override an import name.

An HTTPS origin uses a lowercase DNS name and an optional decimal
nondefault port. A Git URL adds a slash-separated repository path of
nonempty ASCII `[A-Za-z0-9._-]+` components other than `.` and `..`.
Reject userinfo, query strings, fragments, percent escapes, default-port
aliases, redirects, and any form of URL rewriting. Git transports are
restricted to HTTPS with certificate validation. Disable prompts, hooks,
filters, submodules, LFS, alternate object stores, and repository-provided
configuration; read the pinned tree from a private object store without a
checkout. Verify the commit object ID and reject a transport that cannot
retrieve it exactly.

For registry packages, `GET <origin>/v1/packages/<name>/<version>.zip`
returns HTTP 200 and a ZIP archive. Require `application/zip`, no transfer
content encoding other than identity, and no redirect. Do not retry with
different credentials or another origin. Version 1 supports public
repositories and registries; authenticated operation is reserved for an
explicitly configured origin-bound transport. In particular, do not
silently inherit a credential helper or write authorization headers to
diagnostics.

Packages consist of ordinary files, including a root `project.toml`.
File paths use `/`, at most 32 components and 1,024 bytes in total. Each
component is 1–64 ASCII bytes, starts with an alphanumeric character or
underscore, and otherwise uses letters, digits, dot, underscore or hyphen.
Reject trailing dots, DOS device names (also with extensions), case-folded
duplicates, and file/directory conflicts. Synthesize directories; a ZIP may
not declare directory entries. For ZIP, reject encryption, multiple disks,
ZIP64, nonregular entry metadata, conflicting local/central headers, and
other compression methods than store or deflate. Validate streamed size and
CRC before making an entry usable; CRC is not the package identity. For Git,
admit only ordinary blobs (100644 or 100755) and trees, and never materialize
executable mode. Reject submodules, symlinks, and LFS pointers. Bounds per
package: 1,024 files, 16 MiB per file, 64 MiB total expanded file bytes,
and 32 MiB of registry ZIP bytes. The Linux Git transport caps each download
file and the retained object store at 32 MiB; this is not a bound on total
HTTPS protocol traffic. Apply the existing 65,536-byte manifest and
256-module closure limits as well.

For Git, the SHA-256 preimage is ASCII `fern-git-tree-v1` followed by NUL,
the unsigned little-endian 64-bit file count, then, in bytewise path order,
each file's unsigned little-endian 64-bit path length, path bytes, unsigned
little-endian 64-bit content length, and content bytes. Do not include
directories. The registry digest covers the exact received ZIP bytes.

`fern.lock` lives beside the selected workspace or standalone manifest. It
is UTF-8/ASCII, at most 1 MiB, and uses LF with a final newline. The header
is `fern-lock 1`. Following lines are `P|<logical-module>|<kind>|<identity>|<sha256>`
or `E|<parent-module>|<dependency-module>`. `<kind>` is `git` or `registry`;
`<identity>` is the corresponding three manifest fields, so `P` always has
seven fields. The digest is 64 lowercase hex digits. Emit unique `P` rows
sorted by module, then unique `E` rows sorted by parent and dependency, all
bytewise. Record every resolved edge with a remote endpoint; a local-only
graph uses no lock. Reject unknown versions, duplicate/noncanonical rows,
conflicting module names, and stale remote identities or edges. Local
paths and their contents are live, not pinned.

## Resolution and publication

`fern lock` is the explicit resolution update. `--offline` and `--frozen`
apply to `check`, `build`, `run`, and `test`, not `lock`. Both require a
matching lock for remote graphs; `--offline` forbids transport before
looking up packages. Ordinary build commands cannot rewrite a lock
either; only an explicit update may change the graph. Locked online builds
may acquire the exact missing bytes. An integrity mismatch is fatal rather
than repaired by silently replacing a locked identity.

Fern runs a sibling `fern-package-transport` for cache misses or new pins.
The companion uses Git and curl with HTTPS certificate
verification, no redirects or inherited transport configuration, and a
private bounded download. `FERN_PACKAGE_CA_BUNDLE` can name an explicit
absolute trusted CA bundle. An explicit trusted `FERN_PACKAGE_TRANSPORT`
override receives `fern-package-v1`, the kind, the three identity fields,
and an unused absolute payload path as separate arguments. It must supply
the canonical framed Git tree or exact registry ZIP bytes. This override
is a local tool configuration, never a package declaration.
On Windows, Git acquisition needs `FERN_PACKAGE_GIT` pointing to an absolute
trusted `git.exe` with the OpenSSL HTTPS backend. Registry acquisition uses
System32 `curl.exe` or the absolute `FERN_PACKAGE_CURL` override and requires
support for `--no-ssl-auto-client-cert`. The Windows companion gives each
client a clean environment and a job with a deadline and memory limit. It
watches the private scratch directory for size overruns during execution
and rechecks byte limits before admitting any payload. Polling is not a hard
per-write disk quota. Verified cache hits and offline mode do not run the
transport or require either client.

The immutable byte cache is `.fern/packages/<sha256>.tree` for Git or
`.fern/packages/<sha256>.zip` for a registry. Extracted source directories
are `.fern/sources/<sha256>`. Fern rechecks the verified payload and the
selected source bytes before reusing them. `.fern/identities/` records the
first digest acquired for a source identity so an explicit lock refresh
cannot silently accept changed bytes after a package has been removed.
`fern lock` removes the old canonical lock if no remote dependencies remain;
ordinary project commands reject the stale lock.

Keep the verified byte representation in an immutable cache addressed by
digest. It must remain verifiable independently of any extracted copy.
Hold the exclusive workspace lock before reading manifests for a lock
update. Locked readers can fetch under a shared lock because publishing a
download never replaces an existing identity. Flush staged file data and
containing directories, publish entries before writing a lock that
references them, and flush the lock's directory after replacement.
Concurrent identical updates can reuse a verified winner. For an update
that did network I/O without holding the lock, recheck the original lock
under the exclusive lock before publishing; do not overwrite a competing
resolution. An error after rename must report indeterminate durability.
Do not enable on a host without these operations.

Acceptance fixtures must cover exact-pin reuse, identity changes, offline
misses, digest mismatches, case/path collisions, conflicting module names,
concurrent updates, and interrupted publication. Use deterministic fixture
transports; live credentials or a real registry are not prerequisites.
