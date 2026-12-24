#!/usr/bin/env python3
"""Capstone A server soak: one persistent geserver, real time, real clients.

The server fills empty slots with bots and rotates through every map after each
finished match; --clients real geclients (encrypted ENet sessions, prediction,
the bot brain) replace bots and play match after match. The console is driven
through stdin ("status" every --status-seconds), as an operator would.

The run fails on any early exit (server or clients), a failed graceful shutdown,
or memory that is not flat: the median server RSS of the last tenth of the
post-warmup samples may exceed the median of the first tenth by at most
--max-drift-kib. The full RSS range is recorded too. A report is rewritten
every --report-seconds, so a 24-hour run (--seconds 86400) shows progress;
anything shorter is a smoke run and says so (full_24_hour_budget).
"""
import argparse
import json
import os
from pathlib import Path
import secrets
import signal
import statistics
import subprocess
import tempfile
import time


def rss_kib(pid):
    try:
        for line in Path(f'/proc/{pid}/status').read_text().splitlines():
            if line.startswith('VmRSS:'):
                return int(line.split()[1])
    except OSError:
        pass
    return None


def cpu_seconds(pid):
    try:
        fields = Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()
        ticks = os.sysconf(os.sysconf_names['SC_CLK_TCK'])
        return (int(fields[11])+int(fields[12]))/ticks
    except (OSError, IndexError, ValueError):
        return None


def summarize(args, samples, started, ok, error, extra):
    stable = [rss for t, rss in samples if t >= args.warmup]
    tenth = max(1, len(stable)//10)
    drift = (statistics.median(stable[-tenth:])-statistics.median(stable[:tenth])) if len(stable) >= 2 else None
    growth = (max(stable)-min(stable)) if stable else None
    elapsed = time.monotonic()-started
    flat = drift is not None and drift <= args.max_drift_kib
    return dict(ok=ok and flat and elapsed >= args.seconds-1, running=extra.pop('running', False),
                error=error, requested_seconds=args.seconds, elapsed_seconds=round(elapsed, 1),
                warmup_seconds=args.warmup, rss_drift_kib=drift, rss_range_kib=growth,
                max_drift_kib=args.max_drift_kib, full_24_hour_budget=args.seconds >= 86400,
                samples=len(samples), rss_samples=samples, **extra)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', default='build/headless')
    ap.add_argument('--seconds', type=int, default=86400)
    ap.add_argument('--warmup', type=int, default=600)
    ap.add_argument('--sample-seconds', type=int, default=10)
    ap.add_argument('--report-seconds', type=int, default=300)
    ap.add_argument('--status-seconds', type=int, default=300)
    ap.add_argument('--clients', type=int, default=4)
    ap.add_argument('--tick-rate', type=int, choices=[64, 128], default=64)
    ap.add_argument('--round-seconds', type=int, default=105)
    ap.add_argument('--max-drift-kib', type=int, default=4096)
    ap.add_argument('--json', required=True)
    args = ap.parse_args()
    if args.seconds <= args.warmup or args.warmup < 0 or args.sample_seconds <= 0 or not 0 <= args.clients <= 10:
        ap.error('duration must exceed warmup; sampling must be positive; 0-10 clients')
    build = Path(args.build).resolve()
    server_exe, client_exe = build/'games/capstone_fps/geserver', build/'games/capstone_fps/geclients'
    samples, statuses = [], []
    ok, error = True, ''
    started = time.monotonic()
    next_report = started+args.report_seconds
    next_status = started+60
    with tempfile.TemporaryDirectory(prefix='ge-soak-') as temp:
        accounts = Path(temp)/'accounts.txt'
        accounts.write_text(''.join(f'{i} {secrets.token_hex(32)}\n' for i in range(1, 11)))
        port = 27000+secrets.randbelow(20000)
        env = dict(os.environ, GE_SERVER_KEY=secrets.token_hex(32))
        server_log = open(Path(temp)/'server.log', 'w+')
        client_log = open(Path(temp)/'clients.log', 'w+')
        server = subprocess.Popen(
            [str(server_exe), '--accounts', str(accounts), '--port', str(port), '--bots',
             '--tick-rate', str(args.tick_rate), '--round-seconds', str(args.round_seconds),
             '--map', 'maps/switchyard.level', '--map', 'maps/depot.level'],
            env=env, stdin=subprocess.PIPE, stdout=server_log, stderr=subprocess.STDOUT, text=True)
        clients = None
        exit_codes = {}
        try:
            time.sleep(2)
            if args.clients:
                clients = subprocess.Popen(
                    [str(client_exe), '--accounts', str(accounts), '--count', str(args.clients),
                     '--port', str(port), '--timeout', str(args.seconds+3600), '--matches', '1000000'],
                    env=env, stdout=client_log, stderr=subprocess.STDOUT)
            while time.monotonic()-started < args.seconds:
                now = time.monotonic()
                if server.poll() is not None:
                    raise RuntimeError(f'server exited early: {server.returncode}')
                if clients is not None and clients.poll() is not None:
                    raise RuntimeError(f'clients exited early: {clients.returncode}')
                rss = rss_kib(server.pid)
                if rss is not None:
                    samples.append([round(now-started, 1), rss])
                if now >= next_status:
                    server.stdin.write('status\n')
                    server.stdin.flush()
                    next_status = now+args.status_seconds
                if now >= next_report:
                    server_log.seek(0)
                    lines = [l for l in server_log.read().splitlines() if l.startswith('map=')]
                    statuses = lines[-3:]
                    report = summarize(args, samples, started, ok, error, dict(
                        running=True, server_cpu_seconds=cpu_seconds(server.pid),
                        client_rss_kib=rss_kib(clients.pid) if clients else None,
                        last_status=statuses))
                    Path(args.json).write_text(json.dumps(report, indent=2)+'\n')
                    next_report = now+args.report_seconds
                time.sleep(min(args.sample_seconds, max(0.0, args.seconds-(time.monotonic()-started))))
        except Exception as exc:
            ok, error = False, str(exc)
        finally:
            server_cpu = cpu_seconds(server.pid)
            if clients is not None and clients.poll() is None:
                clients.send_signal(signal.SIGTERM)
                try:
                    clients.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    clients.kill()
                    clients.wait()
            if server.poll() is None:
                try:
                    server.stdin.write('shutdown\n')
                    server.stdin.flush()
                    server.wait(timeout=15)
                except (subprocess.TimeoutExpired, BrokenPipeError):
                    server.kill()
                    server.wait()
                    ok, error = False, error or 'graceful shutdown timed out'
            exit_codes = dict(server=server.returncode, clients=clients.returncode if clients else None)
            ok = ok and server.returncode == 0
            server_log.seek(0)
            server_text = server_log.read()
            client_log.seek(0)
            client_text = client_log.read()
            server_log.close()
            client_log.close()
    stats = [json.loads(l)['server'] for l in server_text.splitlines() if l.startswith('{"server"')]
    result = summarize(args, samples, started, ok, error, dict(
        exit_codes=exit_codes, server_cpu_seconds=server_cpu,
        matches_finished=server_text.count('match finished:'),
        maps_loaded=server_text.count('\nmap maps/'),
        last_status=[l for l in server_text.splitlines() if l.startswith('map=')][-3:],
        server_stats=stats[-1] if stats else None,
        server_log_tail=server_text.splitlines()[-8:], client_log_tail=client_text.splitlines()[-4:]))
    Path(args.json).write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps({k: v for k, v in result.items() if k not in ('rss_samples', 'server_stats')}))
    return 0 if result['ok'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
