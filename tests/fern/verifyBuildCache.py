"""Verify an explicit sealed-toolchain cache key and corruption recovery."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fern", type=Path)
    parser.add_argument("compiler", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--debug-bundle", action="store_true")
    mode.add_argument("--debug-without-bundle", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="joyeer-build-cache-") as directory:
        root = Path(directory)
        compiler = args.compiler.resolve()
        identity = root / "sealed-toolchain"
        def seal(sdk):
            return b"fern-sealed-toolchain 1\n" + b"\n".join([b"1" * 64, b"2" * 64, b"3" * 64, sdk * 64]) + b"\n"
        identity.write_bytes(seal(b"4"))
        manifest = root / "project.toml"
        manifest.write_bytes(b'schema-version = 1\n[module]\nname = "cache.app"\nkind = "bin"\n'
                             b'output = "cache-app"\nsources = ["main.joyeer", "first.joyeer", "second.joyeer"]\n'
                             b'dependencies = ["Foundation"]\n')
        first_source = root / "first.joyeer"
        second_source = root / "second.joyeer"
        for empty in (first_source, second_source):
            empty.write_bytes(b"// distinct files with the same bytes\n")
        source = root / "main.joyeer"
        source.write_bytes(b"import Foundation\nfunc main() { print(value: Foundation.decimalString(value: 41)) }\n")
        command = [args.fern, "run", "--release", "--cache-toolchain", identity, "--compiler", compiler]

        def run(expected, hit=False, exit_code=0):
            child = subprocess.run(command, cwd=root, capture_output=True, timeout=90)
            assert child.returncode == exit_code and (expected is None or child.stdout == expected), child
            assert (b"cache hit for module" in child.stderr) == hit, child.stderr
            return child

        with ThreadPoolExecutor(max_workers=2) as pool:
            results = list(pool.map(lambda _: subprocess.run(command, cwd=root, capture_output=True, timeout=90), range(2)))
        assert all(child.returncode == 0 and child.stdout == b"41\n" for child in results), results
        hit = run(b"41\n", hit=True)
        match = re.search(br"running module .* from '([^']+)'", hit.stderr)
        assert match, hit.stderr
        artifact = Path(match.group(1).decode())
        magic = b"\xcf\xfa\xed\xfe" if sys.platform == "darwin" else b"\x7fELF"
        assert (root / artifact).read_bytes().startswith(magic)
        objects = root / ".fern" / "build-cache" / "objects"
        for cached in objects.iterdir():
            cached.write_bytes(b"damaged executable")
        run(b"41\n")
        run(b"41\n", hit=True)
        records = root / ".fern" / "build-cache" / "records"
        for record in records.iterdir():
            record.write_bytes(b"truncated")
        run(b"41\n")
        run(b"41\n", hit=True)
        occupied = next(records.iterdir())
        occupied.unlink()
        occupied.mkdir()
        sentinel = occupied / "keep"
        sentinel.write_bytes(b"not owned by fern")
        run(b"41\n")
        assert sentinel.read_bytes() == b"not owned by fern"
        sentinel.unlink()
        occupied.rmdir()
        run(b"41\n")
        run(b"41\n", hit=True)
        victim = root / "not-a-cache-object"
        victim.write_bytes(b"unrelated file")
        for cached in objects.iterdir():
            cached.unlink()
            cached.symlink_to(victim)
        run(b"41\n")
        assert victim.read_bytes() == b"unrelated file"
        run(b"41\n", hit=True)
        source.write_bytes(b"import Foundation\nfunc main() { print(value: Foundation.decimalString(value: 42)) }\n")
        run(b"42\n")
        run(b"42\n", hit=True)
        old, new = sorted(records.iterdir(), key=lambda entry: entry.stat().st_mtime_ns)
        new.write_bytes(old.read_bytes())
        run(b"42\n")
        run(b"42\n", hit=True)
        identity.write_bytes(seal(b"5"))
        run(b"42\n")
        run(b"42\n", hit=True)
        manifest.write_bytes(manifest.read_bytes() + b"# changed manifest bytes\n")
        run(b"42\n")
        run(b"42\n", hit=True)
        def artifact_path(child):
            match = re.search(br"running module .* from '([^']+)'", child.stderr)
            assert match, child.stderr
            return root / match.group(1).decode()

        def debug_contents(child):
            bundle = Path(str(artifact_path(child)) + ".dSYM")
            return {path.relative_to(bundle).as_posix(): path.read_bytes()
                    for path in bundle.rglob("*") if path.is_file()}

        if args.debug_bundle or args.debug_without_bundle:
            command.remove("--release")
            release_records = set(records.iterdir())
            debug_built = run(b"42\n")
            if args.debug_bundle:
                complete = debug_contents(debug_built)
                assert complete["Contents/Info.plist"]
                dwarf = complete["Contents/Resources/DWARF/cache-app"]
                assert dwarf.startswith(magic)
                assert debug_contents(run(b"42\n", hit=True)) == complete
                debug_record, = set(records.iterdir()) - release_records
                if "Contents/Resources/Relocations/aarch64/cache-app.yml" in complete:
                    rows = debug_record.read_bytes().splitlines(keepends=True)
                    debug_record.write_bytes(b"".join(rows[:-1]))
                    rebuilt = run(b"42\n")
                    assert debug_contents(run(b"42\n", hit=True)) == debug_contents(rebuilt)
                    dwarf = debug_contents(rebuilt)["Contents/Resources/DWARF/cache-app"]
                (objects / hashlib.sha256(dwarf).hexdigest()).unlink()
                rebuilt = run(b"42\n")
                assert debug_contents(run(b"42\n", hit=True)) == debug_contents(rebuilt)
            else:
                for child in (debug_built, run(b"42\n")):
                    assert b"keeping the Debug build without caching it" in child.stderr
                    assert not Path(str(artifact_path(child)) + ".dSYM").exists()
                assert set(records.iterdir()) == release_records
            command.append("--release")
        second_source.unlink()
        os.link(first_source, second_source)
        duplicate = run(None, exit_code=1)
        assert b"supplied more than once" in duplicate.stderr
        second_source.unlink()
        second_source.write_bytes(first_source.read_bytes())
        source.write_bytes(b"not valid Joyeer code\n")
        failed = run(None, exit_code=1)
        assert b"parser.expected-declaration" in failed.stdout and b"running module" not in failed.stderr
        assert not any(path.name.startswith(".stage-") for path in (root / ".fern/build-cache").iterdir())
        assert not any(path.name == ".fern-source-receipt" for path in (root / "target").rglob("*"))
        subprocess.run([args.fern, "clean"], cwd=root, env=dict(os.environ, JOYEER_COMPILER="missing"), check=True)
        assert not list((root / "target").rglob("build-*"))


if __name__ == "__main__":
    main()
