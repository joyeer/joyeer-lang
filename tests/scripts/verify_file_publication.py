"""Verify that concurrent publishers replace the target without exposing partial bytes."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import threading


def publish(program, source, target):
    child = subprocess.run([str(program), str(source), str(target)],
                           capture_output=True, timeout=15)
    if child.returncode != 0 or child.stdout or child.stderr:
        raise RuntimeError(f"publisher exited {child.returncode}: {child.stdout!r} {child.stderr!r}")


def verify_durable_first_writer(program, root, payloads):
    def run(source, target="durable", mode="durable"):
        return subprocess.run([str(program), mode, str(root), source, target],
                              capture_output=True, timeout=15)

    sources = [f"durable-{index}" for index in range(len(payloads))]
    for source, contents in zip(sources, payloads):
        (root / source).write_bytes(contents)
    with ThreadPoolExecutor(max_workers=2) as pool:
        results = list(pool.map(run, sources))
    codes = [result.returncode for result in results]
    if sorted(codes) != [0, 66] or any(result.stdout or result.stderr for result in results):
        raise RuntimeError(f"expected exactly one durable winner and one collision: {results!r}")
    winner = codes.index(0)
    if (root / "durable").read_bytes() != payloads[winner] or (root / sources[winner]).exists():
        raise RuntimeError("published bytes do not match the winning stage")
    if (root / sources[1 - winner]).read_bytes() != payloads[1 - winner]:
        raise RuntimeError("no-replace collision modified the losing stage")
    link = root / "link"
    if os.name == "nt":
        import _winapi

        ordinary = root / "ordinary"
        ordinary.mkdir()
        _winapi.CreateJunction(str(ordinary), str(link))
        try:
            for source, target in [("link", "invalid"), (sources[1 - winner], "link")]:
                rejected = run(source, target, "durable-replace")
                if rejected.returncode != 67 or (root / "invalid").exists() or \
                        link.lstat().st_reparse_tag != stat.IO_REPARSE_TAG_MOUNT_POINT:
                    raise RuntimeError(f"publisher followed or moved a junction: {rejected!r}")
        finally:
            link.rmdir()
    else:
        link.symlink_to("durable")
        rejected = run("link", "invalid")
        if rejected.returncode != 67 or (root / "invalid").exists() or not link.is_symlink():
            raise RuntimeError(f"publisher followed or moved a staging symlink: {rejected!r}")
    loser = 1 - winner
    replacement = run(sources[loser], mode="durable-replace")
    if replacement.returncode != 0 or (root / "durable").read_bytes() != payloads[loser]:
        raise RuntimeError(f"replacement did not publish the complete losing stage: {replacement!r}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("program", type=Path)
    args = parser.parse_args()
    old, first, second = (bytes([value]) * 65536 for value in (0x10, 0x20, 0x30))
    with tempfile.TemporaryDirectory(prefix="joyeer-publish-") as directory:
        root = Path(directory).resolve()
        if os.name == "nt":
            verify_durable_first_writer(args.program, root, [first, second])
            return
        target = root / "published"
        target.write_bytes(old)
        stop = threading.Event()
        ready = threading.Event()
        replaced = threading.Event()
        problems = []

        def watch():
            try:
                while not stop.is_set():
                    contents = target.read_bytes()
                    if contents not in (old, first, second):
                        raise RuntimeError(f"observed unexpected content of {len(contents)} bytes")
                    if contents != old:
                        replaced.set()
                    ready.set()
            except (OSError, RuntimeError) as error:
                problems.append(error)
                ready.set()

        paths = []
        for index in range(8):
            source = root / f"stage-{index}"
            source.write_bytes(first if index % 2 == 0 else second)
            paths.append(source)
        watcher = threading.Thread(target=watch)
        watcher.start()
        try:
            if not ready.wait(5):
                raise RuntimeError("reader did not start")
            with ThreadPoolExecutor(max_workers=2) as pool:
                futures = [pool.submit(publish, args.program, source, target) for source in paths]
                for future in futures:
                    future.result()
            if not replaced.wait(5):
                raise RuntimeError("reader did not observe a published version")
        finally:
            stop.set()
            watcher.join()
        if problems:
            raise RuntimeError(f"concurrent reader failed: {problems[0]}")
        if target.read_bytes() not in (first, second) or any(path.exists() for path in paths):
            raise RuntimeError("publication did not leave exactly the final target")
        if sys.platform.startswith("linux") or sys.platform == "darwin":
            verify_durable_first_writer(args.program, root, [first, second])


if __name__ == "__main__":
    main()
