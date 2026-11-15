#!/usr/bin/env python3
"""Compare two ge_bench reports and fail on a regression (M2-10).

  check_benchmarks.py --baseline OLD.json --current NEW.json [--tolerance 0.10]
  check_benchmarks.py --record NEW.json            # store under benchmarks/results/<commit>.json

A benchmark regresses when its time grows by more than --tolerance (10% by
default), or when it allocates in the timed region and did not before.
Missing baseline benchmarks and failed exit gates also fail. Timings are only
comparable between runs on the same machine and build type: compare a base
and a head build made in the same job, not against a file from another host.
"""
import argparse
import json
import math
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def load(path):
    report = json.loads(Path(path).read_text())
    if report.get("schema") != 1 or not isinstance(report.get("benchmarks"), dict):
        raise SystemExit(f"{path}: not a ge_bench report")
    if not report["benchmarks"] or type(report.get("quick")) is not bool:
        raise SystemExit(f"{path}: missing workloads or quick flag")
    if type(report.get("repeat")) is not int or report["repeat"] < 1:
        raise SystemExit(f"{path}: repeat must be a positive integer")
    gates = report.get("gates", {})
    required = {"ecs_iterate_1m_x3_under_5ms", "ecs_churn_100k_zero_allocations"}
    if not isinstance(gates, dict) or not required <= gates.keys() or any(
            type(value) is not bool for value in gates.values()):
        raise SystemExit(f"{path}: missing or invalid exit gates")
    for name, entry in report["benchmarks"].items():
        if not isinstance(entry, dict):
            raise SystemExit(f"{path}: invalid benchmark {name}")
        ms, allocations = entry.get("ms"), entry.get("allocations")
        if type(ms) not in (int, float) or not math.isfinite(ms) or ms <= 0:
            raise SystemExit(f"{path}: {name}: time must be finite and positive")
        if type(allocations) is not int or allocations < 0:
            raise SystemExit(f"{path}: {name}: allocations must be a nonnegative integer")
    return report


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--baseline", type=Path)
    p.add_argument("--current", type=Path)
    p.add_argument("--tolerance", type=float, default=0.10)
    p.add_argument("--record", type=Path, help="copy this report to benchmarks/results/<commit>.json")
    a = p.parse_args()
    if a.record:
        load(a.record)
        commit = subprocess.run(["git", "rev-parse", "--short=12", "HEAD"], cwd=ROOT, check=True,
                                capture_output=True, text=True).stdout.strip()
        dirty = subprocess.run(["git", "status", "--porcelain"], cwd=ROOT, check=True,
                               capture_output=True, text=True).stdout.strip()
        target = ROOT / "benchmarks" / "results" / f"{commit}{'-dirty' if dirty else ''}.json"
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(a.record, target)
        print(f"recorded {target.relative_to(ROOT)}")
        return 0
    if not a.baseline or not a.current:
        p.error("--baseline and --current are required (or --record)")
    if not 0 <= a.tolerance < 10:
        p.error("--tolerance must be a fraction such as 0.10")
    old, new = load(a.baseline), load(a.current)
    if old.get("quick") or new.get("quick"):
        raise SystemExit("refusing to compare --quick reports: their timings are not meaningful")
    failed = False
    for name in sorted(set(old["benchmarks"]) | set(new["benchmarks"])):
        b, c = old["benchmarks"].get(name), new["benchmarks"].get(name)
        if b is None or c is None:
            print(f"  ----  {name}: only in {'current' if b is None else 'baseline'}")
            failed = failed or c is None
            continue
        change = (c["ms"] - b["ms"]) / b["ms"] if b["ms"] > 0 else 0.0
        slower = change > a.tolerance
        allocates = b.get("allocations", 0) == 0 and c.get("allocations", 0) > 0
        failed = failed or slower or allocates
        note = " (now allocates)" if allocates else ""
        print(f"  {'FAIL' if slower or allocates else ' ok '}  {name}: {b['ms']:.3f} -> {c['ms']:.3f} ms "
              f"({change:+.1%}){note}")
    for gate, ok in sorted(new.get("gates", {}).items()):
        print(f"  gate  {gate}: {'pass' if ok else 'FAIL'}")
        failed = failed or not ok
    print("regression" if failed else "no regression")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
