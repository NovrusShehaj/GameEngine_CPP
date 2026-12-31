#!/usr/bin/env python3
"""Run the M4-07 fuzz campaign and record the results.

Each fuzzer runs single-process for `--seconds` of wall time, which is the same
amount of CPU time for a single-threaded libFuzzer job: the M4 exit gate is
`--seconds 600` (10 CPU-minutes per loader). Fuzzers run `--jobs` at a time,
each on a scratch copy of its checked-in corpus so the repository is never
rewritten. A run fails if libFuzzer exits non-zero, writes a crash/leak/timeout
artifact, or prints a sanitizer report.

Usage:
  scripts/run_fuzz_campaign.py --build build/fuzz --seconds 600 --jobs 6 \
      --report fuzz/campaign-results.md
"""
import argparse
import concurrent.futures
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

FUZZERS = [
    "fuzz_network_protocol",
    "fuzz_cooked_mesh",
    "fuzz_cooked_texture",
    "fuzz_cooked_material",
    "fuzz_cooked_shader",
    "fuzz_cooked_audio",
    "fuzz_cooked_scene",
    "fuzz_cooked_prefab",
    "fuzz_cooked_level",
    "fuzz_cook_manifest",
    "fuzz_component_stream",
    "fuzz_cooked_skeleton",   # R5-01: cooked skeleton payload and runtime build
    "fuzz_cooked_clip",       # R5-01: cooked clip payload and sampler path
    "fuzz_pak_archive",
    "fuzz_tga",
    "fuzz_shader_source",
    "fuzz_shipping_loaders",  # M8-06: Detour tiles and save files
    "fuzz_lua_sandbox",       # M8-07: arbitrary text as a mod script
]

STAT_RE = re.compile(r"^stat::(\w+):\s+(\d+)", re.M)
PROGRESS_RE = re.compile(r"#(\d+)\s+\w+\s+cov: (\d+) ft: (\d+) corp: (\d+)/")
SANITIZER_RE = re.compile(r"ERROR: (AddressSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer)|"
                          r"runtime error:|==\d+==ERROR")


def run_one(build: pathlib.Path, repo: pathlib.Path, name: str, seconds: int, work: pathlib.Path):
    exe = build / "fuzz" / name
    seeds = repo / "fuzz" / "corpora" / name
    corpus = work / f"{name}_corpus"
    artifacts = work / f"{name}_artifacts"
    corpus.mkdir(parents=True, exist_ok=True)
    artifacts.mkdir(parents=True, exist_ok=True)
    if seeds.is_dir():
        for f in seeds.iterdir():
            if f.is_file():
                shutil.copy2(f, corpus / f.name)
    cmd = [str(exe), f"-max_total_time={seconds}", "-rss_limit_mb=2048", "-timeout=10",
           "-print_final_stats=1", f"-artifact_prefix={artifacts}/", str(corpus)]
    env = dict(os.environ)
    env.setdefault("ASAN_OPTIONS", "detect_leaks=1:abort_on_error=1")
    env.setdefault("UBSAN_OPTIONS", "print_stacktrace=1:halt_on_error=1")
    start = time.monotonic()
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env,
                          text=True, errors="replace")
    wall = time.monotonic() - start
    out = proc.stdout
    stats = {k: int(v) for k, v in STAT_RE.findall(out)}
    progress = PROGRESS_RE.findall(out)
    cov = int(progress[-1][1]) if progress else 0
    ft = int(progress[-1][2]) if progress else 0
    corp = int(progress[-1][3]) if progress else 0
    found = sorted(p.name for p in artifacts.iterdir())
    sanitizer = bool(SANITIZER_RE.search(out))
    ok = proc.returncode == 0 and not found and not sanitizer
    (work / f"{name}.log").write_text(out)
    return {
        "fuzzer": name,
        "ok": ok,
        "exit_code": proc.returncode,
        "wall_seconds": round(wall, 1),
        "executions": stats.get("number_of_executed_units", 0),
        "execs_per_sec": stats.get("average_exec_per_sec", 0),
        "peak_rss_mb": stats.get("peak_rss_mb", 0),
        "coverage": cov,
        "features": ft,
        "corpus": corp,
        "seeds": len(list(seeds.iterdir())) if seeds.is_dir() else 0,
        "artifacts": found,
        "sanitizer_report": sanitizer,
        "log_tail": "\n".join(out.splitlines()[-25:]) if not ok else "",
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--build", default="build/fuzz")
    ap.add_argument("--seconds", type=int, default=600)
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--only", nargs="*", default=None)
    ap.add_argument("--report", default=None, help="write a Markdown report here")
    ap.add_argument("--json", default=None, help="write raw JSON results here")
    ap.add_argument("--keep", default=None, help="directory to keep logs/corpora in")
    args = ap.parse_args()

    repo = pathlib.Path(__file__).resolve().parent.parent
    build = (repo / args.build).resolve()
    names = args.only or FUZZERS
    missing = [n for n in names if not (build / "fuzz" / n).exists()]
    if missing:
        print("missing fuzzers (build the 'fuzz' preset first):", ", ".join(missing))
        return 2

    work = pathlib.Path(args.keep).resolve() if args.keep else pathlib.Path(
        tempfile.mkdtemp(prefix="ge_fuzz_campaign_"))
    work.mkdir(parents=True, exist_ok=True)
    print(f"campaign: {len(names)} fuzzers x {args.seconds}s, {args.jobs} at a time; logs in {work}")
    results = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = {pool.submit(run_one, build, repo, n, args.seconds, work): n for n in names}
        for fut in concurrent.futures.as_completed(futures):
            r = fut.result()
            results.append(r)
            print(f"  {'PASS' if r['ok'] else 'FAIL'} {r['fuzzer']}: {r['executions']:,} runs, "
                  f"cov {r['coverage']}, corpus {r['corpus']}, {r['wall_seconds']}s"
                  + ("" if r["ok"] else f"  artifacts={r['artifacts']} exit={r['exit_code']}"))
            if not r["ok"]:
                print(r["log_tail"])
    results.sort(key=lambda r: names.index(r["fuzzer"]))

    if args.json:
        pathlib.Path(args.json).write_text(json.dumps(results, indent=2) + "\n")
    if args.report:
        clang = subprocess.run(["clang++", "--version"], stdout=subprocess.PIPE, text=True).stdout
        lines = [
            "# Fuzz campaign results",
            "",
            f"- Date: {time.strftime('%Y-%m-%d %H:%M %Z')}",
            f"- Budget: {args.seconds} s per fuzzer, single process (= {args.seconds / 60:g} "
            "CPU-minutes each)",
            f"- Toolchain: {clang.splitlines()[0] if clang else 'clang'}; "
            "`-fsanitize=fuzzer,address,undefined`, `detect_leaks=1`",
            f"- Command: `scripts/run_fuzz_campaign.py --build {args.build} --seconds "
            f"{args.seconds} --jobs {args.jobs}`",
            "",
            "| Fuzzer | Result | Executions | Exec/s | Coverage | Features | Corpus (seeds) | Peak RSS |",
            "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |",
        ]
        for r in results:
            lines.append(
                f"| `{r['fuzzer']}` | {'clean' if r['ok'] else 'FAIL'} | {r['executions']:,} | "
                f"{r['execs_per_sec']:,} | {r['coverage']} | {r['features']} | "
                f"{r['corpus']} ({r['seeds']}) | {r['peak_rss_mb']} MB |")
        lines.append("")
        pathlib.Path(args.report).write_text("\n".join(lines) + "\n")
    failed = [r["fuzzer"] for r in results if not r["ok"]]
    print("FAILED: " + ", ".join(failed) if failed else "all fuzzers clean")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
