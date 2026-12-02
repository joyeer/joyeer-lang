#!/usr/bin/env python3
"""Unified Swift-style benchmark driver and report generator for Joyeer.

Joyeer benchmark executables (using the `Benchmark` standard module) measure
workloads in-process with `System.monotonicNanoseconds()` and emit structured
JSONL or CSV lines to stdout. This driver orchestrates building, isolated or
interleaved A/B execution, checksum verification, JSON persistence, paired
Bootstrap 95% confidence intervals, and Swift `compare_perf_tests.py`-style
grouped Markdown and terminal reports.

Subcommands:
    build   Compile selected suites (-O0 / -O2) into a fresh output directory.
    run     Execute baseline (and optional candidate) binaries and save report.json.
    compare Compare two saved report.json files and render text/markdown/json.
    report  Render a saved report.json (single or A/B) as text/markdown/json.
"""

from __future__ import annotations

import argparse
import csv
import io
import json
import math
import os
from pathlib import Path
import platform
import random
import statistics
import subprocess
import sys
from typing import Any


SCHEMA_VERSION = 1
REPOSITORY = Path(__file__).resolve().parent.parent
WORKLOADS_DIR = REPOSITORY / "benchmark" / "workloads"
SUFFIX = ".exe" if os.name == "nt" else ""

SUITES: dict[str, Path] = {
    "arrays": WORKLOADS_DIR / "suite_arrays.joyeer",
    "dicts": WORKLOADS_DIR / "suite_dicts.joyeer",
    "strings": WORKLOADS_DIR / "suite_strings.joyeer",
    "concurrency": WORKLOADS_DIR / "suite_concurrency.joyeer",
    "equality": WORKLOADS_DIR / "suite_equality.joyeer",
}


def run_checked(command: list[str], timeout: int = 180) -> subprocess.CompletedProcess[str]:
    completed = subprocess.run(
        command,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
    )
    if completed.returncode != 0:
        raise RuntimeError(
            f"{command!r} failed ({completed.returncode})\n{completed.stdout}{completed.stderr}"
        )
    return completed


def git_commit() -> str | None:
    try:
        completed = subprocess.run(
            ["git", "rev-parse", "--short=12", "HEAD"],
            cwd=REPOSITORY,
            capture_output=True,
            text=True,
            encoding="utf-8",
            timeout=10,
        )
        if completed.returncode == 0:
            return completed.stdout.strip() or None
    except OSError:
        pass
    return None


def host_metadata() -> dict[str, str]:
    return {
        "os": platform.system(),
        "os_release": platform.release(),
        "machine": platform.machine(),
        "processor": platform.processor(),
        "python": platform.python_version(),
    }


def parse_jsonl_records(text: str) -> list[dict[str, Any]]:
    records: list[dict[str, Any]] = []
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line:
            continue
        parsed = json.loads(line)
        if not isinstance(parsed, dict) or "name" not in parsed or "samples_ns" not in parsed:
            raise ValueError(f"Malformed benchmark JSONL record: {line!r}")
        records.append(parsed)
    return records


def parse_csv_records(text: str) -> list[dict[str, Any]]:
    reader = csv.DictReader(io.StringIO(text))
    records: list[dict[str, Any]] = []
    for row in reader:
        if not row or not row.get("name"):
            continue
        median_ns = int(row["median_ns"])
        records.append(
            {
                "schema": SCHEMA_VERSION,
                "name": row["name"],
                "iterations": int(row["iterations"]),
                "samples_ns": [median_ns],
                "min_ns": int(row["min_ns"]),
                "p25_ns": int(row["p25_ns"]),
                "median_ns": median_ns,
                "p75_ns": int(row["p75_ns"]),
                "p90_ns": int(row["p90_ns"]),
                "p99_ns": int(row["p99_ns"]),
                "max_ns": int(row["max_ns"]),
                "checksum": int(row["checksum"]),
            }
        )
    return records


def parse_benchmark_stdout(text: str, wire_format: str) -> list[dict[str, Any]]:
    if wire_format == "csv":
        return parse_csv_records(text)
    if wire_format == "jsonl":
        return parse_jsonl_records(text)
    raise ValueError(f"Unsupported wire format: {wire_format}")


def percentile_nearest_rank(sorted_values: list[float], numerator: int, denominator: int) -> float:
    n = len(sorted_values)
    rank = (n * numerator + denominator - 1) // denominator
    rank = max(1, min(n, rank))
    return sorted_values[rank - 1]


def summarize_samples(samples_ns_per_op: list[float], iterations: int, checksum: int, executable_bytes: int) -> dict[str, Any]:
    ordered = sorted(samples_ns_per_op)
    return {
        "iterations": iterations,
        "samples_ns_per_op": samples_ns_per_op,
        "min_ns_per_op": ordered[0],
        "p25_ns_per_op": percentile_nearest_rank(ordered, 25, 100),
        "median_ns_per_op": statistics.median(ordered),
        "p75_ns_per_op": percentile_nearest_rank(ordered, 75, 100),
        "p90_ns_per_op": percentile_nearest_rank(ordered, 90, 100),
        "p99_ns_per_op": percentile_nearest_rank(ordered, 99, 100),
        "max_ns_per_op": ordered[-1],
        "checksum": checksum,
        "executable_bytes": executable_bytes,
    }


def paired_bootstrap_comparison(
    baseline_samples: list[float],
    candidate_samples: list[float],
    baseline_bytes: int,
    candidate_bytes: int,
    resamples: int = 10000,
    seed: int = 0,
) -> dict[str, Any]:
    baseline_median = statistics.median(baseline_samples)
    candidate_median = statistics.median(candidate_samples)
    if baseline_median == 0.0:
        median_change_percent = 0.0 if candidate_median == 0.0 else float("inf")
    else:
        median_change_percent = 100.0 * (candidate_median / baseline_median - 1.0)

    count = min(len(baseline_samples), len(candidate_samples))
    ratios = [
        (candidate_samples[i] / baseline_samples[i]) if baseline_samples[i] > 0.0 else 1.0
        for i in range(count)
    ]
    rng = random.Random(seed)
    medians = sorted(
        statistics.median(rng.choices(ratios, k=len(ratios)))
        for _ in range(resamples)
    )
    low_index = max(0, int(0.025 * resamples) - 1)
    high_index = min(resamples - 1, int(0.975 * resamples) - 1)
    interval = [medians[low_index], medians[high_index]]
    paired_ratio = statistics.median(ratios)
    return {
        "median_change_percent": median_change_percent,
        "paired_median_ratio": paired_ratio,
        "paired_median_ratio_ci95": interval,
        "regression_outside_noise": interval[0] > 1.0,
        "improvement_outside_noise": interval[1] < 1.0,
        "executable_bytes_delta": candidate_bytes - baseline_bytes,
    }


def unpaired_bootstrap_comparison(
    baseline_samples: list[float],
    candidate_samples: list[float],
    baseline_bytes: int,
    candidate_bytes: int,
    resamples: int = 10000,
    seed: int = 0,
) -> dict[str, Any]:
    baseline_median = statistics.median(baseline_samples)
    candidate_median = statistics.median(candidate_samples)
    if baseline_median == 0.0:
        median_change_percent = 0.0 if candidate_median == 0.0 else float("inf")
        ratio = 1.0 if candidate_median == 0.0 else float("inf")
    else:
        ratio = candidate_median / baseline_median
        median_change_percent = 100.0 * (ratio - 1.0)
    rng = random.Random(seed)
    ratios: list[float] = []
    for _ in range(resamples):
        b_med = statistics.median(rng.choices(baseline_samples, k=len(baseline_samples)))
        c_med = statistics.median(rng.choices(candidate_samples, k=len(candidate_samples)))
        ratios.append((c_med / b_med) if b_med > 0.0 else 1.0)
    ratios.sort()
    low_index = max(0, int(0.025 * resamples) - 1)
    high_index = min(resamples - 1, int(0.975 * resamples) - 1)
    interval = [ratios[low_index], ratios[high_index]]
    return {
        "median_change_percent": median_change_percent,
        "paired_median_ratio": ratio,
        "paired_median_ratio_ci95": interval,
        "regression_outside_noise": interval[0] > 1.0,
        "improvement_outside_noise": interval[1] < 1.0,
        "executable_bytes_delta": candidate_bytes - baseline_bytes,
    }


def resolve_suites(suite_arg: str, source_arg: Path | None) -> dict[str, Path]:
    if source_arg is not None:
        return {source_arg.stem: source_arg.resolve()}
    if suite_arg == "all":
        return {name: path for name, path in SUITES.items() if path.is_file()}
    names = [part.strip() for part in suite_arg.split(",") if part.strip()]
    selected: dict[str, Path] = {}
    for name in names:
        if name not in SUITES:
            raise ValueError(f"Unknown suite {name!r}; expected one of: all, {', '.join(sorted(SUITES))}")
        selected[name] = SUITES[name]
    return selected


def command_build(args: argparse.Namespace) -> int:
    selected = resolve_suites(args.suite, args.source)
    if not selected:
        raise RuntimeError("No benchmark suites found to build.")

    profiles = [p.strip() for p in args.profiles.split(",") if p.strip()]
    for profile in profiles:
        if profile not in {"O0", "O1", "O2", "O3"}:
            raise ValueError(f"Unsupported profile {profile!r}")

    args.output_dir.mkdir(parents=True, exist_ok=False)
    entries: dict[str, dict[str, Any]] = {}
    for suite_name, source_path in selected.items():
        if not source_path.is_file():
            raise FileNotFoundError(f"Suite source not found: {source_path}")
        for profile in profiles:
            compiler = args.debug_compiler if (profile == "O0" and args.debug_compiler is not None) else args.compiler
            binary = args.output_dir / f"{suite_name}-{profile}{SUFFIX}"
            run_checked([str(compiler), "-" + profile, "-g0", "-o", str(binary), str(source_path)])
            listed = run_checked([str(binary), "--list"])
            cases = [line.strip() for line in listed.stdout.splitlines() if line.strip()]
            if not cases:
                raise RuntimeError(f"{binary} reported no benchmark cases via --list")
            if not args.no_smoke:
                smoke = run_checked([str(binary), "--smoke", "--format", "jsonl"])
                smoke_records = parse_jsonl_records(smoke.stdout)
                if len(smoke_records) != len(cases):
                    raise RuntimeError(
                        f"{binary} --smoke emitted {len(smoke_records)} records, expected {len(cases)}"
                    )
            entries[f"{suite_name}:{profile}"] = {
                "suite": suite_name,
                "profile": profile,
                "source": str(source_path),
                "compiler": str(compiler.resolve()),
                "executable": binary.name,
                "executable_bytes": binary.stat().st_size,
                "cases": cases,
            }

    manifest = {
        "schema": SCHEMA_VERSION,
        "git_commit": git_commit(),
        "host": host_metadata(),
        "compilers": {
            "release": str(args.compiler.resolve()),
            "debug": str(args.debug_compiler.resolve()) if args.debug_compiler is not None else None,
        },
        "binaries": entries,
    }
    manifest_path = args.output_dir / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(f"Built {len(entries)} benchmark binary(ies) into {args.output_dir}")
    return 0


def load_manifest(directory: Path) -> dict[str, Any]:
    manifest_path = directory / "manifest.json"
    if not manifest_path.is_file():
        raise FileNotFoundError(f"Missing manifest.json in {directory}")
    return json.loads(manifest_path.read_text(encoding="utf-8"))


def run_single_invocation(
    executable: Path,
    case_name: str | None,
    warmup: int,
    samples: int,
    min_sample_ms: int,
    iterations: int | None,
    wire_format: str,
) -> list[dict[str, Any]]:
    cmd = [
        str(executable),
        "--warmup",
        str(warmup),
        "--samples",
        str(samples),
        "--min-sample-ms",
        str(min_sample_ms),
        "--format",
        wire_format,
    ]
    if case_name is not None:
        cmd.extend(["--filter", case_name])
    if iterations is not None:
        cmd.extend(["--iterations", str(iterations)])
    completed = run_checked(cmd)
    return parse_benchmark_stdout(completed.stdout, wire_format)


def calibrate_case(executable: Path, case_name: str, min_sample_ms: int, wire_format: str) -> tuple[int, int]:
    records = run_single_invocation(
        executable=executable,
        case_name=case_name,
        warmup=0,
        samples=1,
        min_sample_ms=min_sample_ms,
        iterations=None,
        wire_format=wire_format,
    )
    if len(records) != 1 or records[0]["name"] != case_name:
        raise RuntimeError(f"Calibration for {case_name} returned unexpected records: {records!r}")
    return int(records[0]["iterations"]), int(records[0]["checksum"])


def command_run(args: argparse.Namespace) -> int:
    baseline_manifest = load_manifest(args.baseline_dir)
    candidate_manifest = load_manifest(args.candidate_dir) if args.candidate_dir is not None else None

    suite_filter = set(part.strip() for part in args.suite.split(",") if part.strip()) if args.suite else None
    profile_filter = set(part.strip() for part in args.profile.split(",") if part.strip()) if args.profile else None
    case_filter = set(part.strip() for part in args.filter.split(",") if part.strip()) if args.filter else None

    results: dict[str, Any] = {}
    for key, base_entry in baseline_manifest["binaries"].items():
        suite_name = base_entry["suite"]
        profile = base_entry["profile"]
        if suite_filter and suite_name not in suite_filter:
            continue
        if profile_filter and profile not in profile_filter:
            continue

        base_exe = args.baseline_dir / base_entry["executable"]
        base_bytes = int(base_entry["executable_bytes"])
        cand_exe: Path | None = None
        cand_bytes: int | None = None
        if candidate_manifest is not None:
            if key not in candidate_manifest["binaries"]:
                raise RuntimeError(f"Candidate manifest is missing binary {key!r}")
            cand_entry = candidate_manifest["binaries"][key]
            cand_exe = args.candidate_dir / cand_entry["executable"]
            cand_bytes = int(cand_entry["executable_bytes"])

        cases = [c for c in base_entry["cases"] if (case_filter is None or c in case_filter)]
        if not cases:
            continue

        if args.in_process:
            # Run all cases in one invocation per repetition.
            per_case_base: dict[str, list[float]] = {c: [] for c in cases}
            per_case_cand: dict[str, list[float]] = {c: [] for c in cases}
            per_case_iters: dict[str, int] = {}
            per_case_checksum: dict[str, int] = {}

            # Lock iterations on baseline first so baseline and candidate run identical work.
            locked_iters = args.iterations
            for rep in range(args.repetitions):
                order = ["baseline"] if cand_exe is None else (["candidate", "baseline"] if rep % 2 else ["baseline", "candidate"])
                for label in order:
                    exe = base_exe if label == "baseline" else cand_exe
                    assert exe is not None
                    recs = run_single_invocation(
                        executable=exe,
                        case_name=None,
                        warmup=args.warmup,
                        samples=args.samples,
                        min_sample_ms=args.min_sample_ms,
                        iterations=locked_iters,
                        wire_format=args.wire_format,
                    )
                    by_name = {r["name"]: r for r in recs}
                    for case_name in cases:
                        if case_name not in by_name:
                            raise RuntimeError(f"{exe} omitted case {case_name!r}")
                        rec = by_name[case_name]
                        iters = int(rec["iterations"])
                        checksum = int(rec["checksum"])
                        per_op = [float(ns) / float(iters) for ns in rec["samples_ns"]]
                        if case_name in per_case_checksum and per_case_iters[case_name] == iters:
                            if per_case_checksum[case_name] != checksum:
                                raise RuntimeError(
                                    f"Checksum mismatch for {case_name}: {per_case_checksum[case_name]} vs {checksum}"
                                )
                        else:
                            per_case_iters[case_name] = iters
                            per_case_checksum[case_name] = checksum
                        if label == "baseline":
                            per_case_base[case_name].append(statistics.median(per_op))
                        else:
                            per_case_cand[case_name].append(statistics.median(per_op))

            for case_name in cases:
                case_key = f"{suite_name}/{case_name}-{profile}"
                entry: dict[str, Any] = {
                    "suite": suite_name,
                    "case": case_name,
                    "profile": profile,
                    "baseline": summarize_samples(
                        per_case_base[case_name],
                        per_case_iters[case_name],
                        per_case_checksum[case_name],
                        base_bytes,
                    ),
                }
                if cand_exe is not None and cand_bytes is not None:
                    entry["candidate"] = summarize_samples(
                        per_case_cand[case_name],
                        per_case_iters[case_name],
                        per_case_checksum[case_name],
                        cand_bytes,
                    )
                    entry["comparison"] = paired_bootstrap_comparison(
                        per_case_base[case_name],
                        per_case_cand[case_name],
                        base_bytes,
                        cand_bytes,
                    )
                results[case_key] = entry
        else:
            # Default: isolated subprocess per case (Swift Benchmark_Driver style).
            for case_name in cases:
                if args.iterations is not None:
                    locked_iters = args.iterations
                else:
                    locked_iters, _ = calibrate_case(base_exe, case_name, args.min_sample_ms, args.wire_format)

                base_samples: list[float] = []
                cand_samples: list[float] = []
                expected_checksum: int | None = None

                for rep in range(args.repetitions):
                    order = (
                        ["baseline"]
                        if cand_exe is None
                        else (["candidate", "baseline"] if rep % 2 else ["baseline", "candidate"])
                    )
                    for label in order:
                        exe = base_exe if label == "baseline" else cand_exe
                        assert exe is not None
                        recs = run_single_invocation(
                            executable=exe,
                            case_name=case_name,
                            warmup=args.warmup,
                            samples=args.samples,
                            min_sample_ms=args.min_sample_ms,
                            iterations=locked_iters,
                            wire_format=args.wire_format,
                        )
                        if len(recs) != 1 or recs[0]["name"] != case_name:
                            raise RuntimeError(f"Unexpected output from {exe} for {case_name}: {recs!r}")
                        rec = recs[0]
                        iters = int(rec["iterations"])
                        checksum = int(rec["checksum"])
                        if expected_checksum is None:
                            expected_checksum = checksum
                        elif checksum != expected_checksum:
                            raise RuntimeError(
                                f"Checksum mismatch for {case_name} ({label}): {checksum} != {expected_checksum}"
                            )
                        per_op = [float(ns) / float(iters) for ns in rec["samples_ns"]]
                        value = statistics.median(per_op)
                        if label == "baseline":
                            base_samples.append(value)
                        else:
                            cand_samples.append(value)

                assert expected_checksum is not None
                case_key = f"{suite_name}/{case_name}-{profile}"
                entry = {
                    "suite": suite_name,
                    "case": case_name,
                    "profile": profile,
                    "baseline": summarize_samples(base_samples, locked_iters, expected_checksum, base_bytes),
                }
                if cand_exe is not None and cand_bytes is not None:
                    entry["candidate"] = summarize_samples(cand_samples, locked_iters, expected_checksum, cand_bytes)
                    entry["comparison"] = paired_bootstrap_comparison(
                        base_samples, cand_samples, base_bytes, cand_bytes
                    )
                results[case_key] = entry

    report = {
        "schema": SCHEMA_VERSION,
        "mode": "paired" if candidate_manifest is not None else "single",
        "repetitions": args.repetitions,
        "samples_per_repetition": args.samples,
        "warmup": args.warmup,
        "isolated": not args.in_process,
        "host": host_metadata(),
        "baseline_manifest": {
            "git_commit": baseline_manifest.get("git_commit"),
            "compilers": baseline_manifest.get("compilers"),
        },
        "candidate_manifest": (
            {
                "git_commit": candidate_manifest.get("git_commit"),
                "compilers": candidate_manifest.get("compilers"),
            }
            if candidate_manifest is not None
            else None
        ),
        "workloads": results,
    }
    text = json.dumps(report, indent=2) + "\n"
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(text, encoding="utf-8", newline="\n")

    rendered = render_report(report, args.format)
    print(rendered, end="")
    if args.markdown is not None:
        args.markdown.parent.mkdir(parents=True, exist_ok=True)
        args.markdown.write_text(render_report(report, "markdown"), encoding="utf-8", newline="\n")
    if args.fail_on_regression and has_regression(report):
        return 1
    return 0


def compare_reports(baseline_report: dict[str, Any], candidate_report: dict[str, Any]) -> dict[str, Any]:
    base_workloads = baseline_report.get("workloads", {})
    cand_workloads = candidate_report.get("workloads", {})
    shared_keys = sorted(set(base_workloads) & set(cand_workloads))
    compared: dict[str, Any] = {}
    for key in shared_keys:
        base_item = base_workloads[key]["baseline"]
        cand_item = cand_workloads[key]["baseline"]
        if base_item["iterations"] == cand_item["iterations"] and base_item["checksum"] != cand_item["checksum"]:
            raise RuntimeError(
                f"Checksum mismatch comparing {key}: {base_item['checksum']} vs {cand_item['checksum']}"
            )
        compared[key] = {
            "suite": base_workloads[key].get("suite", ""),
            "case": base_workloads[key].get("case", key),
            "profile": base_workloads[key].get("profile", ""),
            "baseline": base_item,
            "candidate": cand_item,
            "comparison": unpaired_bootstrap_comparison(
                base_item["samples_ns_per_op"],
                cand_item["samples_ns_per_op"],
                int(base_item["executable_bytes"]),
                int(cand_item["executable_bytes"]),
            ),
        }
    return {
        "schema": SCHEMA_VERSION,
        "mode": "compared",
        "host": candidate_report.get("host") or baseline_report.get("host") or host_metadata(),
        "baseline_manifest": baseline_report.get("baseline_manifest"),
        "candidate_manifest": candidate_report.get("baseline_manifest"),
        "workloads": compared,
    }


def has_regression(report: dict[str, Any]) -> bool:
    return any(
        bool(item.get("comparison", {}).get("regression_outside_noise"))
        for item in report.get("workloads", {}).values()
    )


def format_duration(ns: float) -> str:
    if ns >= 1_000_000_000.0:
        return f"{ns / 1_000_000_000.0:.3f} s"
    if ns >= 1_000_000.0:
        return f"{ns / 1_000_000.0:.3f} ms"
    if ns >= 1_000.0:
        return f"{ns / 1_000.0:.2f} us"
    return f"{ns:.2f} ns"


def format_bytes_delta(delta: int) -> str:
    if delta == 0:
        return "0 B"
    sign = "+" if delta > 0 else ""
    return f"{sign}{delta} B"


def classify_comparison(report: dict[str, Any]) -> tuple[list[tuple[str, dict[str, Any]]], list[tuple[str, dict[str, Any]]], list[tuple[str, dict[str, Any]]]]:
    regressions: list[tuple[str, dict[str, Any]]] = []
    improvements: list[tuple[str, dict[str, Any]]] = []
    unchanged: list[tuple[str, dict[str, Any]]] = []
    for key, item in report.get("workloads", {}).items():
        comp = item.get("comparison")
        if comp is None:
            unchanged.append((key, item))
        elif comp["regression_outside_noise"]:
            regressions.append((key, item))
        elif comp["improvement_outside_noise"]:
            improvements.append((key, item))
        else:
            unchanged.append((key, item))
    regressions.sort(key=lambda pair: pair[1]["comparison"]["paired_median_ratio"], reverse=True)
    improvements.sort(key=lambda pair: pair[1]["comparison"]["paired_median_ratio"])
    unchanged.sort(key=lambda pair: pair[0])
    return regressions, improvements, unchanged


def geometric_mean_ratio(workloads: dict[str, Any]) -> float | None:
    ratios = [
        item["comparison"]["paired_median_ratio"]
        for item in workloads.values()
        if "comparison" in item and item["comparison"]["paired_median_ratio"] > 0.0
    ]
    if not ratios:
        return None
    return math.exp(sum(math.log(r) for r in ratios) / len(ratios))


def render_markdown(report: dict[str, Any]) -> str:
    workloads = report.get("workloads", {})
    lines: list[str] = []
    is_comparison = any("comparison" in item for item in workloads.values())

    if not is_comparison:
        lines.append("### Benchmark Results")
        lines.append("")
        lines.append("| Benchmark | Iterations | Min | Median | p90 | p99 | Binary |")
        lines.append("|---|---:|---:|---:|---:|---:|---:|")
        for key in sorted(workloads):
            b = workloads[key]["baseline"]
            lines.append(
                f"| `{key}` | {b['iterations']} | {format_duration(b['min_ns_per_op'])} | "
                f"{format_duration(b['median_ns_per_op'])} | {format_duration(b['p90_ns_per_op'])} | "
                f"{format_duration(b['p99_ns_per_op'])} | {b['executable_bytes']} B |"
            )
    else:
        regressions, improvements, unchanged = classify_comparison(report)

        def emit_section(title: str, rows: list[tuple[str, dict[str, Any]]], mark_noise: bool) -> None:
            if not rows:
                return
            lines.append(f"### {title}")
            lines.append("")
            lines.append("| Benchmark | Baseline | Candidate | Delta | Ratio (95% CI) | Binary Delta |")
            lines.append("|---|---:|---:|---:|---:|---:|")
            for key, item in rows:
                b = item["baseline"]
                c = item["candidate"]
                comp = item["comparison"]
                pct = comp["median_change_percent"]
                sign = "+" if pct > 0 else ""
                noise_tag = " (?)" if (mark_noise and abs(pct) >= 0.05) else ""
                ci = comp["paired_median_ratio_ci95"]
                lines.append(
                    f"| `{key}` | {format_duration(b['median_ns_per_op'])} | "
                    f"{format_duration(c['median_ns_per_op'])} | {sign}{pct:.2f}%{noise_tag} | "
                    f"{comp['paired_median_ratio']:.3f}x [{ci[0]:.3f}, {ci[1]:.3f}] | "
                    f"{format_bytes_delta(comp['executable_bytes_delta'])} |"
                )
            lines.append("")

        emit_section("Regressions", regressions, mark_noise=False)
        emit_section("Improvements", improvements, mark_noise=False)
        emit_section("Within Noise & Unchanged", unchanged, mark_noise=True)

        lines.append("### Summary")
        lines.append("")
        gmean = geometric_mean_ratio(workloads)
        gmean_text = f"{gmean:.3f}x" if gmean is not None else "n/a"
        lines.append(
            f"- Total: {len(workloads)} | Regressions: {len(regressions)} | "
            f"Improvements: {len(improvements)} | Within noise / unchanged: {len(unchanged)} | "
            f"Geometric mean ratio (candidate/baseline): {gmean_text}"
        )

    host = report.get("host") or {}
    if host:
        lines.append(
            f"- Host: {host.get('os', '?')} {host.get('os_release', '')} ({host.get('machine', '?')})"
        )
    lines.append("")
    return "\n".join(lines)


def render_text(report: dict[str, Any]) -> str:
    workloads = report.get("workloads", {})
    is_comparison = any("comparison" in item for item in workloads.values())
    lines: list[str] = []
    if not is_comparison:
        lines.append(f"{'BENCHMARK':<42} {'MIN':>12} {'MEDIAN':>12} {'P90':>12} {'P99':>12}")
        lines.append("-" * 94)
        for key in sorted(workloads):
            b = workloads[key]["baseline"]
            lines.append(
                f"{key:<42} {format_duration(b['min_ns_per_op']):>12} "
                f"{format_duration(b['median_ns_per_op']):>12} "
                f"{format_duration(b['p90_ns_per_op']):>12} "
                f"{format_duration(b['p99_ns_per_op']):>12}"
            )
    else:
        regressions, improvements, unchanged = classify_comparison(report)
        for heading, rows, mark_noise in (
            ("REGRESSIONS", regressions, False),
            ("IMPROVEMENTS", improvements, False),
            ("WITHIN NOISE / UNCHANGED", unchanged, True),
        ):
            if not rows:
                continue
            lines.append(heading)
            lines.append(f"{'BENCHMARK':<38} {'BASELINE':>11} {'CANDIDATE':>11} {'DELTA':>11} {'RATIO (95% CI)':>24}")
            lines.append("-" * 99)
            for key, item in rows:
                b = item["baseline"]
                c = item["candidate"]
                comp = item["comparison"]
                pct = comp["median_change_percent"]
                sign = "+" if pct > 0 else ""
                noise = " (?)" if (mark_noise and abs(pct) >= 0.05) else ""
                ci = comp["paired_median_ratio_ci95"]
                ratio_str = f"{comp['paired_median_ratio']:.3f}x [{ci[0]:.3f},{ci[1]:.3f}]"
                lines.append(
                    f"{key:<38} {format_duration(b['median_ns_per_op']):>11} "
                    f"{format_duration(c['median_ns_per_op']):>11} {sign + f'{pct:.2f}%' + noise:>11} "
                    f"{ratio_str:>24}"
                )
            lines.append("")
        gmean = geometric_mean_ratio(workloads)
        gmean_text = f"{gmean:.3f}x" if gmean is not None else "n/a"
        lines.append(
            f"Summary: total={len(workloads)} regressions={len(regressions)} "
            f"improvements={len(improvements)} noise/unchanged={len(unchanged)} geomean={gmean_text}"
        )
    return "\n".join(lines) + "\n"


def render_report(report: dict[str, Any], fmt: str) -> str:
    if fmt == "json":
        return json.dumps(report, indent=2) + "\n"
    if fmt == "markdown":
        return render_markdown(report)
    if fmt == "text":
        return render_text(report)
    raise ValueError(f"Unsupported report format: {fmt}")


def command_compare(args: argparse.Namespace) -> int:
    baseline = json.loads(args.baseline.read_text(encoding="utf-8"))
    candidate = json.loads(args.candidate.read_text(encoding="utf-8"))
    compared = compare_reports(baseline, candidate)
    rendered = render_report(compared, args.format)
    if args.output is not None:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(rendered, encoding="utf-8", newline="\n")
    print(rendered, end="")
    if args.fail_on_regression and has_regression(compared):
        return 1
    return 0


def command_report(args: argparse.Namespace) -> int:
    report = json.loads(args.input.read_text(encoding="utf-8"))
    rendered = render_report(report, args.format)
    if args.output is not None:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(rendered, encoding="utf-8", newline="\n")
    print(rendered, end="")
    if args.fail_on_regression and has_regression(report):
        return 1
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    p_build = sub.add_parser("build", help="Compile benchmark suites into a fresh output directory")
    p_build.add_argument("--suite", default="all", help="all or comma-separated suite names")
    p_build.add_argument("--source", type=Path, help="Optional single .joyeer benchmark file")
    p_build.add_argument("--compiler", type=Path, required=True, help="Release joyeer compiler")
    p_build.add_argument("--debug-compiler", type=Path, help="Optional Debug joyeer compiler used for -O0")
    p_build.add_argument("--profiles", default="O0,O2", help="Comma-separated optimization profiles (default: O0,O2)")
    p_build.add_argument("--output-dir", type=Path, required=True, help="Fresh output directory")
    p_build.add_argument("--no-smoke", action="store_true", help="Skip smoke verification after building")
    p_build.set_defaults(action=command_build)

    p_run = sub.add_parser("run", help="Run built benchmarks and produce report.json")
    p_run.add_argument("--baseline-dir", type=Path, required=True)
    p_run.add_argument("--candidate-dir", type=Path)
    p_run.add_argument("--suite", help="Optional comma-separated suite filter")
    p_run.add_argument("--profile", help="Optional comma-separated profile filter (e.g. O2)")
    p_run.add_argument("--filter", help="Optional comma-separated case name filter")
    p_run.add_argument("--repetitions", type=int, default=15)
    p_run.add_argument("--warmup", type=int, default=1)
    p_run.add_argument("--samples", type=int, default=1)
    p_run.add_argument("--min-sample-ms", type=int, default=50)
    p_run.add_argument("--iterations", type=int, help="Override automatic calibration with fixed iteration count")
    p_run.add_argument("--in-process", action="store_true", help="Run all cases in one process per repetition")
    p_run.add_argument("--wire-format", choices=("jsonl", "csv"), default="jsonl")
    p_run.add_argument("--report", type=Path, required=True, help="Destination JSON report path")
    p_run.add_argument("--format", choices=("text", "markdown", "json"), default="text")
    p_run.add_argument("--markdown", type=Path, help="Optional path to also write a Markdown report")
    p_run.add_argument("--fail-on-regression", action="store_true")
    p_run.set_defaults(action=command_run)

    p_compare = sub.add_parser("compare", help="Compare two saved report.json files")
    p_compare.add_argument("--baseline", type=Path, required=True)
    p_compare.add_argument("--candidate", type=Path, required=True)
    p_compare.add_argument("--format", choices=("text", "markdown", "json"), default="markdown")
    p_compare.add_argument("--output", type=Path)
    p_compare.add_argument("--fail-on-regression", action="store_true")
    p_compare.set_defaults(action=command_compare)

    p_report = sub.add_parser("report", help="Render a saved report.json")
    p_report.add_argument("--input", type=Path, required=True)
    p_report.add_argument("--format", choices=("text", "markdown", "json"), default="markdown")
    p_report.add_argument("--output", type=Path)
    p_report.add_argument("--fail-on-regression", action="store_true")
    p_report.set_defaults(action=command_report)

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.command == "run":
        if args.repetitions < 1:
            parser.error("--repetitions must be at least 1")
        if args.samples < 1:
            parser.error("--samples must be at least 1")
        if args.warmup < 0:
            parser.error("--warmup must be non-negative")
        if args.iterations is not None and args.iterations < 1:
            parser.error("--iterations must be at least 1")
    return args.action(args)


if __name__ == "__main__":
    sys.exit(main())
