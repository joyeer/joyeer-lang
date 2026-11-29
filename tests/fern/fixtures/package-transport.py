#!/usr/bin/env python3
"""Fixture transport; it never uses the network."""

import os
from pathlib import Path
import sys
import time


def main():
    if len(sys.argv) != 7 or sys.argv[1] != "fern-package-v1":
        return 2
    _, _, kind, origin, revision, subdirectory, destination = sys.argv
    fixture = Path(os.environ["FERN_TEST_PACKAGES"])
    with (fixture / "calls").open("a", encoding="ascii") as log:
        log.write(f"{kind}|{origin}|{revision}|{subdirectory}\n")
    key = revision if kind == "git" else revision + "-" + subdirectory
    if os.environ.get("FERN_TEST_INTERRUPT"):
        Path(destination).write_bytes(b"partial payload")
        return 1
    if os.environ.get("FERN_TEST_WAIT"):
        (fixture / "ready").touch()
        deadline = time.monotonic() + 10
        while not (fixture / "release").exists():
            if time.monotonic() > deadline:
                return 1
            time.sleep(0.01)
    with Path(destination).open("xb") as output:
        output.write((fixture / key).read_bytes())
    return 0


if __name__ == "__main__":
    sys.exit(main())
