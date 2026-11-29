"""Verify locked package graphs without invoking any network transport."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import io
import os
from pathlib import Path
import stat
import struct
import subprocess
import sys
import tempfile
import time
import zipfile


IDENTITY = "https://example.invalid/repo.git|" + "1" * 40 + "|."
LEAF_IDENTITY = "https://example.invalid/leaf.git|" + "2" * 40 + "|."


def tree(files):
    entries = [b"fern-git-tree-v1\0", struct.pack("<Q", len(files))]
    for path, data in sorted(files.items()):
        name = path.encode("ascii")
        entries.extend((struct.pack("<Q", len(name)), name, struct.pack("<Q", len(data)), data))
    return b"".join(entries)


def module(name, kind, pins=(), registry=()):
    return (f'schema-version = 1\n[module]\nname = "{name}"\nkind = "{kind}"\n'
            + ('output = "app"\n' if kind == "bin" else "")
            + 'sources = ["main.joyeer"]\ndependencies = []\n'
            + ('git-dependencies = [' + ", ".join(f'"{pin}"' for pin in pins) + "]\n" if pins else "")
            + ('registry-dependencies = [' + ", ".join(f'"{pin}"' for pin in registry) + "]\n" if registry else ""))

def assert_mode_options(fern, root):
    for options in (["lock", "--offline"], ["lock", "--frozen"], ["clean", "--frozen"],
                    ["build", "--offline", "--offline"]):
        run([str(fern), *options], root, 2, b"duplicate or invalid project option")


def registry_zip(files, special=None):
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for path, data in files.items():
            archive.writestr(path, data)
        if special is not None:
            archive.writestr(special, b"main.joyeer")
    return buffer.getvalue()


def run(args, cwd, expected, message=None, extra_env=None):
    env = dict(os.environ, FERN_PACKAGE_TRANSPORT=str(cwd / "transport fixture"),
               GIT_CONFIG_GLOBAL=str(cwd / "missing-git-config"), https_proxy="http://127.0.0.1:1")
    if extra_env:
        env.update(extra_env)
    result = subprocess.run(args, cwd=cwd, env=env, capture_output=True, timeout=30)
    if result.returncode != expected or (message is not None and message not in result.stderr):
        raise AssertionError(f"{args[1:]}: {result.returncode} {result.stdout!r} {result.stderr!r}")
    return result


def output(result):
    return result.stdout.replace(b"\r\n", b"\n")


def remove_payload(path):
    if os.name == "nt":
        path.chmod(stat.S_IWRITE)
    path.unlink()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fern", type=Path)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("--registry", action="store_true")
    parser.add_argument("--transport-driver", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="joyeer-locked-packages-") as directory:
        root = Path(directory)
        assert_mode_options(args.fern, root)
        store = root / ".fern" / "packages"
        store.mkdir(parents=True)
        (root / "project.toml").write_text(module("test.app", "bin", [IDENTITY]), encoding="ascii")
        (root / "main.joyeer").write_text(
            "import remote.lib\nfunc main() { print(value: remote.lib.answer()) }\n", encoding="ascii")
        package = tree({
            "project.toml": module("remote.lib", "source", [LEAF_IDENTITY]).encode(),
            "main.joyeer": b"import remote.leaf\npublic func answer(): Int { return remote.leaf.value() + 1 }\n",
        })
        leaf = tree({
            "project.toml": module("remote.leaf", "source").encode(),
            "main.joyeer": b"public func value(): Int { return 41 }\n",
        })
        digest = hashlib.sha256(package).hexdigest()
        leaf_digest = hashlib.sha256(leaf).hexdigest()
        lock = root / "fern.lock"
        baseline = (f"fern-lock 1\nP|remote.leaf|git|{LEAF_IDENTITY}|{leaf_digest}\n"
                    f"P|remote.lib|git|{IDENTITY}|{digest}\n"
                    "E|remote.lib|remote.leaf\nE|test.app|remote.lib\n").encode()
        lock.write_bytes(baseline)
        command = [str(args.fern), "run", "--release", "--compiler", str(args.compiler)]
        offline = command + ["--offline"]
        run(offline, root, 1, b"offline package cache miss")
        (store / f"{digest}.tree").write_bytes(package)
        (store / f"{leaf_digest}.tree").write_bytes(leaf)
        with ThreadPoolExecutor(max_workers=2) as pool:
            results = list(pool.map(lambda _: run(offline, root, 0), range(2)))
        assert all(output(good) == b"42\n" for good in results)
        if sys.platform == "darwin":
            # A dotted module is not a macOS application bundle. Both writers
            # must publish outside any .app directory, even when a sibling runs.
            profile = root / "target/release"
            assert not (profile / "test.app").exists()
            for generation in ("build-1", "build-2"):
                assert (profile / "test-app" / generation / ".fern-generation-v1").read_bytes() == b"app"
        assert {entry.name for entry in (root / ".fern" / "sources").iterdir()} == {digest, leaf_digest}
        frozen = run(command + ["--frozen"], root, 0)
        assert output(frozen) == b"42\n"
        assert lock.read_bytes() == baseline

        lock.write_bytes(baseline.replace(b"fern-lock 1", b"fern-lock 2"))
        run(offline, root, 1, b"unsupported fern.lock version")
        lock.write_bytes(baseline.replace(b"E|test.app|remote.lib\n", b""))
        run(offline, root, 1, b"stale lock dependency edges")
        lock.write_bytes(baseline)
        (store / f"{leaf_digest}.tree").write_bytes(leaf + b"bad")
        run(offline, root, 1, b"package digest mismatch")
        (store / f"{leaf_digest}.tree").write_bytes(leaf)

        extracted = root / ".fern" / "sources" / leaf_digest / "main.joyeer"
        original = extracted.read_bytes()
        assert not extracted.stat().st_mode & 0o222
        if os.name == "nt":
            # Keep the read-only original and substitute bytes at its old name.
            sealed = extracted.with_name("sealed.joyeer")
            extracted.rename(sealed)
            extracted.write_bytes(original.replace(b"41", b"42"))
        else:
            extracted.chmod(0o600)
            extracted.write_bytes(original.replace(b"41", b"42"))
        run(offline, root, 1, b"extracted package source digest mismatch")
        if os.name == "nt":
            extracted.unlink()
            sealed.rename(extracted)
        else:
            extracted.write_bytes(original)

        aliases = tree({
            "project.toml": module("remote.leaf", "source").encode(),
            "main.joyeer": b"public func value(): Int { return 0 }\n",
            "Prefix/a": b"",
            "prefix/b": b"",
        })
        alias_digest = hashlib.sha256(aliases).hexdigest()
        (store / f"{alias_digest}.tree").write_bytes(aliases)
        lock.write_bytes(baseline.replace(leaf_digest.encode(), alias_digest.encode()))
        run(offline, root, 1, b"portable path collision")

        # Acquire exact pins via an explicit, deterministic transport. It is
        # not a dependency-controlled command and offline must never invoke it.
        transport_script = Path(__file__).parent / "fixtures/package-transport.py"
        transport = args.transport_driver
        if transport is None:
            transport = root / "transport fixture"
            transport.write_bytes(transport_script.read_bytes())
            transport.chmod(0o700)
        fixtures = root / "fixtures"
        fixtures.mkdir()
        (fixtures / ("1" * 40)).write_bytes(package)
        (fixtures / ("2" * 40)).write_bytes(leaf)
        env = dict(FERN_PACKAGE_TRANSPORT=str(transport), FERN_TEST_PACKAGES=str(fixtures),
                   FERN_TEST_PYTHON=sys.executable, FERN_TEST_TRANSPORT_SCRIPT=str(transport_script))
        lock.unlink()
        remove_payload(store / f"{digest}.tree")
        remove_payload(store / f"{leaf_digest}.tree")
        run(offline, root, 1, b"matching fern.lock", env)
        assert not (fixtures / "calls").exists()
        command_lock = [str(args.fern), "lock"]
        holder = subprocess.Popen(command_lock, cwd=root,
                                  env=dict(os.environ, **env, FERN_TEST_WAIT="1"),
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            deadline = time.monotonic() + 8
            while not (fixtures / "ready").exists() and holder.poll() is None and time.monotonic() < deadline:
                time.sleep(0.01)
            assert (fixtures / "ready").exists(), "transport did not start"
            run(command_lock, root, 1, b"lock package workspace", env)
            assert not lock.exists()
            (fixtures / "release").touch()
            stdout, stderr = holder.communicate(timeout=10)
            assert holder.returncode == 0, (stdout, stderr)
        finally:
            if holder.poll() is None:
                holder.kill()
                holder.communicate()
        assert lock.read_bytes() == baseline
        run(command_lock, root, 0, extra_env=env)
        assert lock.read_bytes() == baseline
        assert len((fixtures / "calls").read_text().splitlines()) == 2
        remove_payload(store / f"{digest}.tree")
        run(offline, root, 1, b"offline package cache miss", env)
        assert len((fixtures / "calls").read_text().splitlines()) == 2
        run(command + ["--frozen"], root, 1, b"package transport",
            dict(env, FERN_TEST_INTERRUPT="1"))
        assert lock.read_bytes() == baseline and not (store / f"{digest}.tree").exists()
        frozen = run(command + ["--frozen"], root, 0, extra_env=env)
        assert output(frozen) == b"42\n" and lock.read_bytes() == baseline
        assert (store / f"{digest}.tree").read_bytes() == package
        (root / "project.toml").write_text(module("test.app", "bin"), encoding="ascii")
        (root / "main.joyeer").write_text("func main() { print(value: 5) }\n", encoding="ascii")
        run(offline, root, 1, b"stale fern.lock", env)
        run(command_lock, root, 0, extra_env=env)
        assert not lock.exists()
        assert output(run(offline, root, 0, extra_env=env)) == b"5\n"
        (root / "project.toml").write_text(module("test.app", "bin", [IDENTITY]), encoding="ascii")
        changed = package.replace(b"+ 1", b"+ 2")
        changed_digest = hashlib.sha256(changed).hexdigest()
        (fixtures / ("1" * 40)).write_bytes(changed)
        run(command_lock, root, 1, b"immutable package digest", env)
        assert not lock.exists()
        assert not (store / f"{changed_digest}.tree").exists()
        (store / f"{changed_digest}.tree").write_bytes(changed)
        lock.write_bytes(baseline.replace(digest.encode(), changed_digest.encode()))
        run(offline, root, 1, b"immutable package digest", env)
    if args.registry:
        with tempfile.TemporaryDirectory(prefix="joyeer-locked-registry-") as directory:
            root = Path(directory)
            store = root / ".fern" / "packages"
            store.mkdir(parents=True)
            identity = "https://example.invalid|example-registry|1.2.3"
            (root / "project.toml").write_text(module("test.app", "bin", registry=[identity]), encoding="ascii")
            (root / "main.joyeer").write_text(
                "import remote.lib\nfunc main() { print(value: remote.lib.answer()) }\n", encoding="ascii")
            files = {"project.toml": module("remote.lib", "source").encode(),
                     "main.joyeer": b"public func answer(): Int { return 73 }\n"}
            lock = root / "fern.lock"

            def cache(data):
                digest = hashlib.sha256(data).hexdigest()
                (store / f"{digest}.zip").write_bytes(data)
                lock.write_bytes((f"fern-lock 1\nP|remote.lib|registry|{identity}|{digest}\n"
                                  "E|test.app|remote.lib\n").encode())

            executable = [str(args.fern), "run", "--release", "--compiler", str(args.compiler), "--offline"]
            archive = registry_zip(files)
            cache(archive)
            assert output(run(executable, root, 0)) == b"73\n"
            bad = bytearray(archive)
            position = bad.find(b"main.joyeer")
            assert position >= 0
            bad[position] = ord("x")  # Change the local name, not the central directory.
            cache(bytes(bad))
            run(executable, root, 1, b"nonregular or inconsistent")
            special = zipfile.ZipInfo("link")
            special.create_system = 3
            special.external_attr = 0o120777 << 16
            cache(registry_zip(files, special=special))
            run(executable, root, 1, b"nonregular or inconsistent")

            class StreamingArchive(io.BytesIO):
                def seek(self, offset, whence=0):
                    raise io.UnsupportedOperation("not seekable")

            stream = StreamingArchive()
            with zipfile.ZipFile(stream, "w", compression=zipfile.ZIP_DEFLATED) as writer:
                for path, data in files.items():
                    writer.writestr(path, data)
            streaming = bytearray(stream.getvalue())
            cache(streaming)
            assert output(run(executable, root, 0)) == b"73\n"
            descriptor = streaming.index(b"PK\x07\x08")
            streaming[descriptor + 4] ^= 1
            cache(streaming)
            run(executable, root, 1, b"nonregular or inconsistent")


if __name__ == "__main__":
    main()
