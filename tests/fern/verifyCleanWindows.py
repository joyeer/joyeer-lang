"""Verify Windows cleanup on NTFS through the native Fern executable."""

import argparse
import os
from pathlib import Path
import stat
import subprocess
import tempfile
import _winapi


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fern", type=Path)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("host_fixture", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="joyeer-clean-") as directory:
        root = Path(directory)
        env = dict(os.environ, JOYEER_COMPILER=str(root / "missing compiler.exe"))

        def fern(*options, expected=0, message=None):
            operation = subprocess.run([args.fern, *options], cwd=root, env=env,
                                       capture_output=True, timeout=30)
            assert operation.returncode == expected, operation
            if message is not None:
                assert message in operation.stderr, operation

        fern("init", root, "--name", "verify.clean", "--output", "sample")
        fern("build", "--compiler", args.compiler)
        fern("build", "--release", "--compiler", args.compiler)
        deb = root / "target/debug/verify.clean/build-1"
        rel = root / "target/release/verify.clean/build-1"
        assert (deb / "sample.exe").is_file() and (deb / "sample.pdb").is_file()
        assert (rel / "sample.exe").is_file()

        for options in [("clean",), ("build", "--compiler", args.compiler,
                                      "--bin-dir", root / "explicit-out")]:
            locked = subprocess.run([args.host_fixture, "shared-directory-lock", root,
                                     args.fern, *options], cwd=root, env=env,
                                    capture_output=True, timeout=15)
            assert locked.returncode == 1 and b"another fern operation" in locked.stderr, locked
            assert (deb / "sample.exe").is_file() and not (root / "explicit-out").exists()
        fern("build", "--compiler", args.compiler, "--bin-dir", deb, expected=1,
             message=b"--bin-dir must not name a managed build generation")

        sentinel = deb / "unrelated.txt"
        sentinel.write_bytes(b"keep")
        fern("clean", expected=1, message=b"inspect owned generation")
        assert sentinel.read_bytes() == b"keep" and (deb / "sample.exe").is_file()
        sentinel.unlink()
        fern("clean", "--release")
        assert not rel.exists() and (deb / "sample.exe").is_file()

        moved = root / "relocated generation"
        deb.rename(moved)
        _winapi.CreateJunction(str(moved), str(deb))
        fern("clean", expected=1, message=b"open for clean")
        assert os.lstat(deb).st_reparse_tag == stat.IO_REPARSE_TAG_MOUNT_POINT
        assert (moved / "sample.exe").is_file()
        deb.rmdir()
        retired = deb.with_name(".fern-clean-build-1")
        moved.rename(retired)
        legacy = deb.with_name("build-2")
        legacy.mkdir()
        (legacy / ".fern-generation-staging").write_bytes(b"sample")
        (legacy / "sample.exe").write_bytes(b"the compiler might still be running")
        fern("clean")
        fern("clean")
        assert not retired.exists() and not deb.exists()
        assert (legacy / "sample.exe").read_bytes() == b"the compiler might still be running"

        legacy = root / "target/debug/verify.clean/build-1"
        legacy.mkdir()
        (legacy / "sample.exe").write_bytes(b"unowned")
        fern("clean")
        assert (legacy / "sample.exe").read_bytes() == b"unowned"


if __name__ == "__main__":
    main()
