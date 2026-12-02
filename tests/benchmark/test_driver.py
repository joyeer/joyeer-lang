"""Unit tests for benchmark/driver.py (JSONL/CSV parsing, A/B pairing, bootstrap, reporting)."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "benchmark"))
import driver


class DriverUnitTests(unittest.TestCase):
    def test_parse_jsonl_and_csv(self):
        jsonl = (
            '{"schema":1,"name":"alpha","iterations":4,"samples_ns":[400,440,420],'
            '"min_ns":400,"p25_ns":400,"median_ns":420,"p75_ns":440,"p90_ns":440,'
            '"p99_ns":440,"max_ns":440,"checksum":99}\n'
        )
        recs = driver.parse_benchmark_stdout(jsonl, "jsonl")
        self.assertEqual(len(recs), 1)
        self.assertEqual(recs[0]["name"], "alpha")
        self.assertEqual(recs[0]["iterations"], 4)
        self.assertEqual(recs[0]["samples_ns"], [400, 440, 420])
        self.assertEqual(recs[0]["checksum"], 99)

        csv_text = (
            "name,iterations,samples,min_ns,p25_ns,median_ns,p75_ns,p90_ns,p99_ns,max_ns,checksum\n"
            '"alpha,1",4,3,400,400,420,440,440,440,440,99\n'
        )
        csv_recs = driver.parse_benchmark_stdout(csv_text, "csv")
        self.assertEqual(len(csv_recs), 1)
        self.assertEqual(csv_recs[0]["name"], "alpha,1")
        self.assertEqual(csv_recs[0]["median_ns"], 420)
        self.assertEqual(csv_recs[0]["checksum"], 99)

    def test_paired_bootstrap_detects_regression_improvement_and_noise(self):
        base = [100.0, 101.0, 99.0, 100.5, 99.5, 100.2, 99.8, 100.1, 99.9, 100.0]
        regressed = [v * 1.25 for v in base]
        improved = [v * 0.75 for v in base]
        noisy = [101.0, 99.0, 101.0, 99.0, 100.5, 99.5, 100.5, 99.5, 100.0, 100.0]

        r = driver.paired_bootstrap_comparison(base, regressed, 1000, 1200)
        self.assertTrue(r["regression_outside_noise"])
        self.assertFalse(r["improvement_outside_noise"])
        self.assertAlmostEqual(r["paired_median_ratio"], 1.25, places=3)
        self.assertEqual(r["executable_bytes_delta"], 200)

        imp = driver.paired_bootstrap_comparison(base, improved, 1000, 950)
        self.assertFalse(imp["regression_outside_noise"])
        self.assertTrue(imp["improvement_outside_noise"])
        self.assertAlmostEqual(imp["paired_median_ratio"], 0.75, places=3)
        self.assertEqual(imp["executable_bytes_delta"], -50)

        same = driver.paired_bootstrap_comparison(base, noisy, 1000, 1000)
        self.assertFalse(same["regression_outside_noise"])
        self.assertFalse(same["improvement_outside_noise"])

    def test_markdown_grouping_and_fail_on_regression(self):
        base_samples = [1000.0] * 10
        report = {
            "schema": 1,
            "mode": "paired",
            "host": {"os": "TestOS", "os_release": "1.0", "machine": "arm64"},
            "workloads": {
                "arrays/slow-O2": {
                    "suite": "arrays",
                    "case": "slow",
                    "profile": "O2",
                    "baseline": driver.summarize_samples(base_samples, 1, 10, 4096),
                    "candidate": driver.summarize_samples([1300.0] * 10, 1, 10, 4200),
                    "comparison": driver.paired_bootstrap_comparison(base_samples, [1300.0] * 10, 4096, 4200),
                },
                "arrays/fast-O2": {
                    "suite": "arrays",
                    "case": "fast",
                    "profile": "O2",
                    "baseline": driver.summarize_samples(base_samples, 1, 20, 4096),
                    "candidate": driver.summarize_samples([700.0] * 10, 1, 20, 4000),
                    "comparison": driver.paired_bootstrap_comparison(base_samples, [700.0] * 10, 4096, 4000),
                },
                "arrays/flat-O2": {
                    "suite": "arrays",
                    "case": "flat",
                    "profile": "O2",
                    "baseline": driver.summarize_samples([1000.0, 1020.0] * 5, 1, 30, 4096),
                    "candidate": driver.summarize_samples([1020.0, 1000.0] * 5, 1, 30, 4096),
                    "comparison": driver.paired_bootstrap_comparison(
                        [1000.0, 1020.0] * 5, [1020.0, 1000.0] * 5, 4096, 4096
                    ),
                },
            },
        }
        md = driver.render_report(report, "markdown")
        self.assertIn("### Regressions", md)
        self.assertIn("### Improvements", md)
        self.assertIn("### Within Noise & Unchanged", md)
        self.assertLess(md.index("### Regressions"), md.index("### Improvements"))
        self.assertLess(md.index("### Improvements"), md.index("### Within Noise & Unchanged"))
        self.assertIn("`arrays/slow-O2`", md)
        self.assertIn("+104 B", md)
        self.assertIn("`arrays/fast-O2`", md)
        self.assertIn("-96 B", md)
        self.assertTrue(driver.has_regression(report))

        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "report.json"
            path.write_text(json.dumps(report), encoding="utf-8")
            rc = driver.main(["report", "--input", str(path), "--format", "text", "--fail-on-regression"])
            self.assertEqual(rc, 1)

    def test_interleaved_run_and_checksum_rejection(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            base_dir = root / "base"
            cand_dir = root / "cand"
            base_dir.mkdir()
            cand_dir.mkdir()
            for d, size in ((base_dir, 5000), (cand_dir, 5100)):
                (d / "suite-O2").write_bytes(b"x" * size)
                (d / "manifest.json").write_text(
                    json.dumps(
                        {
                            "schema": 1,
                            "git_commit": "abc123",
                            "binaries": {
                                "arrays:O2": {
                                    "suite": "arrays",
                                    "profile": "O2",
                                    "executable": "suite-O2",
                                    "executable_bytes": size,
                                    "cases": ["case_a"],
                                }
                            },
                        }
                    ),
                    encoding="utf-8",
                )

            call_order = []

            def fake_run(cmd, timeout=180):
                exe = Path(cmd[0])
                is_cand = exe.parent == cand_dir
                call_order.append("cand" if is_cand else "base")
                ns = 2000 if is_cand else 1000
                line = json.dumps(
                    {
                        "schema": 1,
                        "name": "case_a",
                        "iterations": 2,
                        "samples_ns": [ns],
                        "min_ns": ns,
                        "p25_ns": ns,
                        "median_ns": ns,
                        "p75_ns": ns,
                        "p90_ns": ns,
                        "p99_ns": ns,
                        "max_ns": ns,
                        "checksum": 777,
                    }
                )
                return subprocess.CompletedProcess(cmd, 0, stdout=line + "\n", stderr="")

            report_path = root / "out.json"
            with patch.object(driver, "run_checked", side_effect=fake_run):
                rc = driver.main(
                    [
                        "run",
                        "--baseline-dir",
                        str(base_dir),
                        "--candidate-dir",
                        str(cand_dir),
                        "--iterations",
                        "2",
                        "--repetitions",
                        "4",
                        "--report",
                        str(report_path),
                    ]
                )
            self.assertEqual(rc, 0)
            # Alternating A/B order across 4 repetitions: base, cand, cand, base, base, cand, cand, base.
            self.assertEqual(call_order, ["base", "cand", "cand", "base", "base", "cand", "cand", "base"])
            saved = json.loads(report_path.read_text(encoding="utf-8"))
            item = saved["workloads"]["arrays/case_a-O2"]
            self.assertAlmostEqual(item["baseline"]["median_ns_per_op"], 500.0)
            self.assertAlmostEqual(item["candidate"]["median_ns_per_op"], 1000.0)
            self.assertTrue(item["comparison"]["regression_outside_noise"])

            # Checksum mismatch between baseline and candidate must raise.
            def mismatch_run(cmd, timeout=180):
                exe = Path(cmd[0])
                checksum = 888 if exe.parent == cand_dir else 777
                line = json.dumps(
                    {
                        "schema": 1,
                        "name": "case_a",
                        "iterations": 2,
                        "samples_ns": [1000],
                        "min_ns": 1000,
                        "p25_ns": 1000,
                        "median_ns": 1000,
                        "p75_ns": 1000,
                        "p90_ns": 1000,
                        "p99_ns": 1000,
                        "max_ns": 1000,
                        "checksum": checksum,
                    }
                )
                return subprocess.CompletedProcess(cmd, 0, stdout=line + "\n", stderr="")

            with patch.object(driver, "run_checked", side_effect=mismatch_run):
                with self.assertRaisesRegex(RuntimeError, "Checksum mismatch"):
                    driver.main(
                        [
                            "run",
                            "--baseline-dir",
                            str(base_dir),
                            "--candidate-dir",
                            str(cand_dir),
                            "--iterations",
                            "2",
                            "--repetitions",
                            "2",
                            "--report",
                            str(root / "mismatch.json"),
                        ]
                    )


if __name__ == "__main__":
    unittest.main()
