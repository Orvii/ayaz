import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "scripts/check_performance_edge_fixture.py"
SPEC = importlib.util.spec_from_file_location("check_performance_edge_fixture", SCRIPT)
CHECKER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(CHECKER)


def workers(synthetic=True):
    return {"kind": "workers", "synthetic": synthetic, "baseline": [4, 5],
            "comparison": [6, 7] if synthetic else None,
            "target": 7 if synthetic else None}


def texture(arm):
    return {"arm": arm, "host_etc2": arm == "C", "ayaz_emulated": arm != "C",
            "etc2_images": 100, "bc_preferred": None if arm == "C" else arm == "A",
            "bc_allocs": {"A": 80, "B": 0, "C": None}[arm]}


class PerformanceEdgeFixtureTest(unittest.TestCase):
    def test_workers_synthetic_reports_exact_count_matches(self):
        ok, report = CHECKER.check_workers(workers())
        self.assertTrue(ok)
        self.assertEqual(report, {"status": "synthetic-only", "baseline_min": 4,
                                  "baseline_max": 5, "comparison_min": 6,
                                  "comparison_max": 7, "target_sample_matches": 1,
                                  "synthetic_target": 7, "samples": 2})

    def test_workers_baseline_only_does_not_accept_a_live_comparison(self):
        ok, report = CHECKER.check_workers(workers(False))
        self.assertFalse(ok)
        self.assertEqual(report["status"], "baseline-only")
        with self.assertRaises(ValueError):
            CHECKER.check_workers({**workers(), "synthetic": False})

    def test_workers_reject_bool_and_unequal_windows(self):
        for baseline in ([True, 5], [3, 4, 5]):
            with self.subTest(baseline=baseline), self.assertRaises(ValueError):
                CHECKER.check_workers({**workers(), "baseline": baseline})

    def test_etc2_accepts_all_three_valid_pair_types(self):
        for order in ("ABBA", "ACCA", "BCCB"):
            with self.subTest(order=order):
                ok, report = CHECKER.check_textures(
                    {"kind": "etc2", "synthetic": True,
                     "runs": [texture(arm) for arm in order]})
                self.assertTrue(ok)
                self.assertEqual(report["status"], "route-consistent")
                self.assertTrue(report["synthetic"])

    def test_etc2_rejects_non_counterbalanced_order(self):
        with self.assertRaises(ValueError):
            CHECKER.check_textures({"kind": "etc2", "synthetic": True,
                                    "runs": [texture(arm) for arm in "ABAB"]})

    def test_etc2_rejects_wrong_or_unobserved_routes(self):
        cases = (
            ("A", {"bc_allocs": 0}, "no-bc-allocations-observed"),
            ("B", {"bc_allocs": 1}, "bc-fallback-or-route-mismatch"),
            ("B", {"bc_allocs": None}, "bc-format-coverage-missing"),
            ("A", {"host_etc2": True}, "ayaz-route-mismatch"),
            ("C", {"ayaz_emulated": True}, "host-route-mismatch"),
            ("C", {"host_etc2": False}, "host-route-mismatch"),
            ("C", {"etc2_images": 0}, "no-etc2-texture-use"),
        )
        for arm, overrides, expected in cases:
            other = "B" if arm == "A" else "A"
            with self.subTest(arm=arm, overrides=overrides):
                ok, report = CHECKER.check_textures(
                    {"kind": "etc2", "synthetic": True,
                     "runs": [{**texture(arm), **overrides}, texture(other),
                              texture(other), texture(arm)]})
                self.assertFalse(ok)
                self.assertEqual(report["runs"][0]["route"], expected)

    def test_cli_exit_codes_and_does_not_echo_fixture_data(self):
        cases = ((json.dumps(workers()), 0), (json.dumps(workers(False)), 1),
                 ('{"kind":"workers","kind":"private-marker"}', 2),
                 (json.dumps({**workers(), "private-marker": "private-marker"}), 2),
                 (" " * 65_537, 2))
        with tempfile.TemporaryDirectory() as folder:
            fixture = Path(folder) / "input.json"
            for data, exit_code in cases:
                with self.subTest(exit_code=exit_code):
                    fixture.write_text(data, encoding="utf-8")
                    result = subprocess.run([sys.executable, "-B", str(SCRIPT), str(fixture)],
                                            capture_output=True, text=True, check=False)
                    self.assertEqual(result.returncode, exit_code)
                    self.assertNotIn("private-marker", result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
