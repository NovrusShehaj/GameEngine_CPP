"""Regression tests for the M2 benchmark gate, using adversarial reports."""
import copy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "scripts/check_benchmarks.py"
REPORT = {
    "schema": 1,
    "quick": False,
    "repeat": 7,
    "gates": {"ecs_iterate_1m_x3_under_5ms": True,
              "ecs_churn_100k_zero_allocations": True},
    "benchmarks": {"iterate": {"ms": 1.0, "allocations": 0}},
}


class BenchmarkGateTests(unittest.TestCase):
    def compare(self, report):
        with tempfile.TemporaryDirectory() as directory:
            old = Path(directory) / "old.json"
            new = Path(directory) / "new.json"
            old.write_text(json.dumps(REPORT))
            new.write_text(json.dumps(report))
            return subprocess.run(
                [sys.executable, str(SCRIPT), "--baseline", str(old), "--current", str(new)],
                capture_output=True, text=True, check=False)

    def test_same_report_passes(self):
        self.assertEqual(self.compare(REPORT).returncode, 0)

    def test_slowdown_fails(self):
        report = copy.deepcopy(REPORT)
        report["benchmarks"]["iterate"]["ms"] = 1.11
        self.assertNotEqual(self.compare(report).returncode, 0)

    def test_new_allocations_fail(self):
        report = copy.deepcopy(REPORT)
        report["benchmarks"]["iterate"]["allocations"] = 1
        self.assertNotEqual(self.compare(report).returncode, 0)

    def test_failed_gate_fails(self):
        report = copy.deepcopy(REPORT)
        report["gates"]["ecs_churn_100k_zero_allocations"] = False
        self.assertNotEqual(self.compare(report).returncode, 0)

    def test_missing_benchmark_fails(self):
        report = copy.deepcopy(REPORT)
        report["benchmarks"] = {"different": {"ms": 1.0, "allocations": 0}}
        self.assertNotEqual(self.compare(report).returncode, 0)

    def test_invalid_measurements_fail(self):
        for field, value in [("ms", float("nan")), ("ms", -1), ("ms", 0),
                             ("allocations", -1), ("allocations", 1.5)]:
            with self.subTest(field=field, value=value):
                report = copy.deepcopy(REPORT)
                report["benchmarks"]["iterate"][field] = value
                self.assertNotEqual(self.compare(report).returncode, 0)

    def test_missing_gates_fail(self):
        report = copy.deepcopy(REPORT)
        report["gates"] = {}
        self.assertNotEqual(self.compare(report).returncode, 0)

    def test_quick_reports_are_not_comparable(self):
        report = copy.deepcopy(REPORT)
        report["quick"] = True
        self.assertNotEqual(self.compare(report).returncode, 0)


if __name__ == "__main__":
    unittest.main()
