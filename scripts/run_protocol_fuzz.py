#!/usr/bin/env python3
"""Budget protocol fuzzing by measured child CPU time, not wall-clock time.

Runs fuzz_network_protocol (ASan + UBSan + LSan, libFuzzer) in chunks of at most
60 s per process, --jobs processes at a time sharing one corpus, until the
children have consumed --cpu-seconds of user+system CPU (getrusage). Any crash,
leak, timeout, OOM or sanitizer report fails the run, and its reproducer is kept
next to the JSON report. One CPU-hour is --cpu-seconds 3600.
"""
import argparse
import json
import os
from pathlib import Path
import resource
import shutil
import subprocess
import tempfile
import time


def cpu():
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    return usage.ru_utime+usage.ru_stime


def executed_units(text):
    """libFuzzer's final 'stat::number_of_executed_units: N' (the key itself
    contains '::', so split on the last colon only)."""
    total = 0
    for line in text.splitlines():
        if line.startswith('stat::number_of_executed_units:'):
            total += int(line.rsplit(':', 1)[1])
    return total


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', default='build/fuzz')
    ap.add_argument('--cpu-seconds', type=int, default=3600)
    ap.add_argument('--jobs', type=int, default=1)
    ap.add_argument('--json', required=True)
    args = ap.parse_args()
    if args.cpu_seconds <= 0 or args.jobs <= 0:
        ap.error('CPU budget and jobs must be positive')
    exe = Path(args.build).resolve()/'fuzz/fuzz_network_protocol'
    seeds = Path(__file__).resolve().parent.parent/'fuzz/corpora/fuzz_network_protocol'
    start_cpu, start_wall = cpu(), time.monotonic()
    env = dict(os.environ, ASAN_OPTIONS='detect_leaks=1:abort_on_error=1',
               UBSAN_OPTIONS='print_stacktrace=1:halt_on_error=1')
    logs, stats = [], []
    ok = True
    executions = 0
    with tempfile.TemporaryDirectory(prefix='ge-protocol-fuzz-') as temp:
        work = Path(temp)
        shutil.copytree(seeds, work/'corpus')
        (work/'artifacts').mkdir()
        running = []

        def launch(chunk):
            log = open(work/f'log-{len(logs)+len(running)}.txt', 'w+')
            command = [str(exe), f'-max_total_time={chunk}', '-rss_limit_mb=2048', '-timeout=10',
                       '-print_final_stats=1', f'-artifact_prefix={work}/artifacts/', str(work/'corpus')]
            running.append((subprocess.Popen(command, env=env, stdout=log, stderr=subprocess.STDOUT), log))

        def failed(text, code):
            return (code != 0 or any((work/'artifacts').iterdir()) or 'runtime error:' in text
                    or 'ERROR: AddressSanitizer' in text or 'ERROR: LeakSanitizer' in text)

        while ok:
            spent = cpu()-start_cpu
            # Estimate in-flight work so the budget is not overshot by much.
            remaining = args.cpu_seconds-spent-60*len(running)
            while ok and len(running) < args.jobs and remaining > 0:
                launch(max(1, min(60, int(remaining)+1)))
                remaining -= 60
            if not running:
                break
            proc, log = running[0]
            proc.wait(timeout=600)
            running.pop(0)
            log.seek(0)
            text = log.read()
            log.close()
            logs.append(text[-2500:])
            executions += executed_units(text)
            if failed(text, proc.returncode):
                ok = False
        for proc, log in running:
            proc.wait(timeout=600)
            log.seek(0)
            text = log.read()
            log.close()
            logs.append(text[-2500:])
            executions += executed_units(text)
            if failed(text, proc.returncode):
                ok = False
        measured = cpu()-start_cpu
        result = dict(ok=ok, requested_cpu_seconds=args.cpu_seconds, measured_cpu_seconds=round(measured, 3),
                      wall_seconds=round(time.monotonic()-start_wall, 3), jobs=args.jobs,
                      executions=executions, full_one_cpu_hour_budget=measured >= 3600,
                      corpus_files=len(list((work/'corpus').iterdir())), log_tails=logs[-6:])
        if not ok:
            artifacts = Path(args.json).with_suffix('.artifacts')
            shutil.copytree(work/'artifacts', artifacts, dirs_exist_ok=True)
            result['artifacts'] = str(artifacts)
    Path(args.json).write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps({k: v for k, v in result.items() if k != 'log_tails'}))
    return 0 if ok else 1


if __name__ == '__main__':
    raise SystemExit(main())
