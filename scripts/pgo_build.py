#!/usr/bin/env python3
"""Profile-guided release build (M8-01): instrument, train, optimize, measure.

  pgo_build.py --work DIR --train-demo A.gedemo [--train-demo ...]
               --measure-demo B.gedemo [--measure-demo ...] --baseline build/shipping

1. Configures DIR/gen with the shipping preset plus GAMEENGINE_PGO=GENERATE
   and builds the workload programs (gedemo, m7_capture, geserver).
2. Trains: replays the --train-demo recordings and runs an open-world
   capture, so the profile covers the match simulation and world streaming.
3. Configures DIR/use with GAMEENGINE_PGO=USE on that profile and builds.
4. Measures the PGO build against --baseline (LTO without PGO) on different
   inputs (--measure-demo, a longer capture): CPU time, best of --repeat runs,
   and checks every replay still reaches the recorded final hash.

Recordings replay only on a build whose simulation is identical to the one
that recorded them; a hash mismatch fails the run (it would also mean PGO
changed results, which IEEE arithmetic without contraction must not).
"""
import argparse
import json
import os
from pathlib import Path
import resource
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
TARGETS = ["gedemo", "m7_capture", "geserver"]


def run(command, **kwargs):
    print("+", " ".join(map(str, command)), flush=True)
    return subprocess.run(list(map(str, command)), check=True, **kwargs)


def cpu_seconds(command):
    """User+system CPU of one child run, and its stdout."""
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    result = subprocess.run(list(map(str, command)), check=True, capture_output=True, text=True)
    after = resource.getrusage(resource.RUSAGE_CHILDREN)
    return (after.ru_utime - before.ru_utime) + (after.ru_stime - before.ru_stime), result.stdout


def programs(build):
    return {"gedemo": build / "games/capstone_fps/gedemo",
            "m7_capture": build / "tools/m7_capture/m7_capture"}


def configure(build, mode, profile, extra):
    run(["cmake", "--preset", "shipping", "-B", build, "-DGAMEENGINE_BUILD_TESTS=OFF",
         "-DGAMEENGINE_BUILD_TOOLS=ON", f"-DGAMEENGINE_PGO={mode}",
         f"-DGAMEENGINE_PROFILE_PATH={profile}", *extra], cwd=ROOT)
    run(["cmake", "--build", build, "--target", *TARGETS, "--parallel", str(os.cpu_count() or 4)],
        cwd=ROOT)


def workload(build, demos, capture_seconds, work):
    exe = programs(build)
    results = {}
    for index, demo in enumerate(demos):
        seconds, out = cpu_seconds([exe["gedemo"], "--no-crash-handler", demo])
        # Recordings often share a file name: key by position and parent too.
        key = f"demo{index}:{Path(demo).parent.name}/{Path(demo).name}"
        results[key] = {"cpu_seconds": seconds, "replay": json.loads(out)}
    seconds, _ = cpu_seconds([exe["m7_capture"], "--mode", "both", "--seconds", capture_seconds,
                              "--warmup", "1", "--quiet", "--output", work / "capture"])
    results[f"m7_capture_{capture_seconds}s"] = {"cpu_seconds": seconds}
    return results


def best(build, demos, capture_seconds, work, repeat):
    runs = [workload(build, demos, capture_seconds, work) for _ in range(repeat)]
    out = {}
    for key in runs[0]:
        out[key] = dict(runs[0][key])
        out[key]["cpu_seconds"] = min(r[key]["cpu_seconds"] for r in runs)
    return out


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--work", required=True, type=Path)
    p.add_argument("--baseline", required=True, type=Path, help="LTO shipping build without PGO")
    p.add_argument("--train-demo", action="append", required=True, type=Path)
    p.add_argument("--measure-demo", action="append", required=True, type=Path)
    p.add_argument("--repeat", type=int, default=5)
    p.add_argument("--json", type=Path)
    p.add_argument("--cmake-arg", action="append", default=[], help="extra configure arguments")
    a = p.parse_args()
    work = a.work.resolve()
    profile = work / "profile"
    shutil.rmtree(profile, ignore_errors=True)
    profile.mkdir(parents=True)
    gen, use = work / "gen", work / "use"

    configure(gen, "GENERATE", profile, a.cmake_arg)
    workload(gen, a.train_demo, "300", work)  # training run: the instrumented build
    if not list(profile.rglob("*.gcda")) and not list(profile.glob("*.profraw")):
        raise SystemExit("training produced no profile")
    use_profile = profile
    raws = list(profile.glob("*.profraw"))
    if raws:  # Clang: merge raw profiles
        use_profile = work / "merged.profdata"
        run(["llvm-profdata", "merge", f"-output={use_profile}", *raws])
    configure(use, "USE", use_profile, a.cmake_arg)

    baseline = best(a.baseline.resolve(), a.measure_demo, "600", work, a.repeat)
    optimized = best(use, a.measure_demo, "600", work, a.repeat)
    report = {"schema": 1, "repeat": a.repeat, "baseline_build": str(a.baseline.resolve()),
              "pgo_build": str(use), "workloads": {}}
    ok = True
    for key in baseline:
        b, o = baseline[key]["cpu_seconds"], optimized[key]["cpu_seconds"]
        entry = {"baseline_cpu_seconds": round(b, 4), "pgo_cpu_seconds": round(o, 4),
                 "speedup": round(b / o, 3) if o > 0 else None}
        if "replay" in baseline[key]:
            same = baseline[key]["replay"] == optimized[key]["replay"] and \
                optimized[key]["replay"].get("finished")
            entry["replay_identical"] = bool(same)
            ok = ok and bool(same)
        report["workloads"][key] = entry
    report["ok"] = ok
    text = json.dumps(report, indent=2)
    print(text)
    if a.json:
        a.json.write_text(text + "\n")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
