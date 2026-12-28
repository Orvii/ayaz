"""Offline Linux/glibc subprocess checks; no package installation."""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


RUNNER = Path(__file__).resolve().parents[2] / "scripts/run_host_allocator_ab.py"


class HostAllocatorAB(unittest.TestCase):
    def run_harness(self, *args):
        return subprocess.run([sys.executable, RUNNER, "--rounds", "3", "--idle-ms", "0", *args],
                              capture_output=True, text=True, timeout=90)

    def test_missing_library_skips_without_result(self):
        with tempfile.TemporaryDirectory() as directory:
            result = self.run_harness("--jemalloc", str(Path(directory) / "absent.so"))
        self.assertEqual(result.returncode, 77, result.stderr)
        self.assertEqual(result.stdout, "")
        self.assertIn("no A/B ran", result.stderr)

    def test_baseline_and_bounds(self):
        result = self.run_harness("--baseline-only")
        self.assertEqual(result.returncode, 0, result.stderr)
        report = json.loads(result.stdout)
        self.assertEqual(report["orders"], [["glibc"]])
        metrics = report["runs"][0]["metrics"]
        self.assertEqual(metrics["correctness"], "passed")
        self.assertEqual(metrics["handoff_frees"], 1536)
        self.assertEqual(metrics["lifetimes"], 7808)
        self.assertEqual(metrics["samples"], 96)
        self.assertLessEqual(metrics["address_limit_bytes"], 768 << 20)
        self.assertLessEqual(metrics["p50_ns"], metrics["p99_ns"])
        result = self.run_harness("--baseline-only", "--rounds", "16385")
        self.assertEqual(result.returncode, 2, result.stderr)

    def test_incorrect_existing_library_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            library = Path(directory) / "not-a-library.so"
            library.write_text("not an ELF object\n")
            result = self.run_harness("--jemalloc", str(library))
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertEqual(result.stdout, "")
        self.assertIn("jemalloc child exit", result.stderr)

    @unittest.skipUnless(os.environ.get("AYAZ_TEST_JEMALLOC"), "opt into an installed candidate")
    def test_three_alternating_pairs(self):
        library = Path(os.environ["AYAZ_TEST_JEMALLOC"]).resolve(strict=True)
        result = self.run_harness("--jemalloc", str(library))
        self.assertEqual(result.returncode, 0, result.stderr)
        report = json.loads(result.stdout)
        self.assertEqual(report["orders"], [["glibc", "jemalloc"], ["jemalloc", "glibc"],
                                            ["glibc", "jemalloc"]])
        self.assertEqual(len(report["runs"]), 6)
        for run in report["runs"]:
            metrics = run["metrics"]
            self.assertEqual(metrics["correctness"], "passed")
            self.assertTrue(metrics["allocator_version"])
            self.assertEqual(Path(metrics["allocator_path"]).resolve() == library,
                             run["allocator"] == "jemalloc")


if __name__ == "__main__":
    unittest.main()
