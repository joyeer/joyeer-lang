"""Measure the cost of a library array's element access against the builtin array (decision 0026, stage 2).

Builds array_index_flat.joyeer with the compiler (the builtin `a[i]`) and array_index_library.joyeer with
array-addressor-probe (the `array_element` addressor of 0025, over the minimal library in
array_buffer_prelude.joyeer), at -O0 and -O2, then times the two interleaved and compares them with the paired
bootstrap of benchmark_concurrency.py. The report treats the builtin array as the baseline and the library
array as the candidate, so a ratio above 1 is a cost of the library array.
Pass --candidate-compiler instead of --probe to compile the flat workload with the real library compiler.

    python benchmark/workloads/benchmark_addressor.py --compiler <joyeer> --probe <array-addressor-probe> \
        --output-dir <new-directory> --report <report.json> [--debug none|lines|full] [--repetitions 15]
"""

import argparse
import json
import os
from pathlib import Path
import statistics
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import driver as shared_driver

# name -> (builtin program, library program, expected output). Both programs of a pair print the same value.
PAIRS = {
    "index": ("array_index_flat", "array_index_library", "221165568000\n"),
    "drop": ("array_drop_flat", "array_drop_library", "8000000\n"),
}
PROFILES = ("O0", "O2")
SUFFIX = ".exe" if os.name == "nt" else ""

HERE = Path(__file__).resolve().parent
DEBUG_FLAGS = {"none": ["-g0"], "lines": ["-g"], "full": ["-gfull"]}
PROBE_FLAGS = {"none": [], "lines": ["--lines"], "full": ["--full"]}


def executable(directory: Path, workload: str, profile: str) -> Path:
    return directory / (workload + "-" + profile + SUFFIX)


def sample(path: Path, expected: str) -> float:
    start = time.perf_counter()
    completed = shared_driver.run_checked([str(path)], timeout=120)
    elapsed = time.perf_counter() - start
    if completed.stdout != expected or completed.stderr:
        raise RuntimeError(
            f"{path} produced unexpected output: stdout={completed.stdout!r}, stderr={completed.stderr!r}"
        )
    return elapsed


def build(args):
    flat_name, library_name, expected = PAIRS[args.workload]
    baseline = args.output_dir / "builtin"
    candidate = args.output_dir / "library"
    baseline.mkdir(parents=True, exist_ok=False)
    candidate.mkdir(parents=True, exist_ok=False)
    for profile in PROFILES:
        flat = executable(baseline, flat_name, profile)
        shared_driver.run_checked(
            [str(args.compiler), "-" + profile, *DEBUG_FLAGS[args.debug], "-o", str(flat),
             str(HERE / (flat_name + ".joyeer"))]
        )
        library = executable(candidate, flat_name, profile)
        if args.candidate_compiler is not None:
            shared_driver.run_checked(
                [str(args.candidate_compiler), "-" + profile, *DEBUG_FLAGS[args.debug], "-o", str(library),
                 str(HERE / (flat_name + ".joyeer"))]
            )
        else:
            shared_driver.run_checked(
                [str(args.probe), str(HERE / (library_name + ".joyeer")),
                 str(HERE / "array_buffer_prelude.joyeer"), str(library), "--" + profile,
                 *PROBE_FLAGS[args.debug]]
            )
        for path in (flat, library):
            sample(path, expected)
    return baseline, candidate, flat_name, expected


def measure(baseline_dir: Path, candidate_dir: Path, flat_name: str, expected: str, repetitions: int, report_path: Path):
    report = {"repetitions": repetitions, "workloads": {}}
    for profile in PROFILES:
        paths = {
            "baseline": executable(baseline_dir, flat_name, profile),
            "candidate": executable(candidate_dir, flat_name, profile),
        }
        for path in paths.values():
            sample(path, expected)
        samples = {"baseline": [], "candidate": []}
        for rep in range(repetitions):
            order = ["candidate", "baseline"] if rep % 2 else ["baseline", "candidate"]
            for label in order:
                samples[label].append(sample(paths[label], expected))
        comp = shared_driver.paired_bootstrap_comparison(
            samples["baseline"],
            samples["candidate"],
            paths["baseline"].stat().st_size,
            paths["candidate"].stat().st_size,
        )
        result = {
            label: {
                "seconds": values,
                "minimum": min(values),
                "median": statistics.median(values),
                "executable_bytes": paths[label].stat().st_size,
            }
            for label, values in samples.items()
        }
        result.update(comp)
        report["workloads"][flat_name + "-" + profile] = result
    text = json.dumps(report, indent=2) + "\n"
    report_path.write_text(text, encoding="utf-8", newline="\n")
    print(text, end="")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", type=Path, required=True)
    candidate = parser.add_mutually_exclusive_group(required=True)
    candidate.add_argument("--probe", type=Path)
    candidate.add_argument("--candidate-compiler", type=Path)
    parser.add_argument("--output-dir", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--workload", choices=sorted(PAIRS), default="index")
    parser.add_argument("--debug", choices=sorted(DEBUG_FLAGS), default="none")
    parser.add_argument("--repetitions", type=int, default=15)
    args = parser.parse_args()
    baseline, candidate_dir, flat_name, expected = build(args)
    measure(baseline, candidate_dir, flat_name, expected, args.repetitions, args.report)


if __name__ == "__main__":
    main()
