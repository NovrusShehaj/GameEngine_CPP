#!/usr/bin/env python3
"""Capstone A network gate: a real ENet match through an impaired UDP link.

Ten geclients (each a full encrypted NetworkClient driven by the bot brain)
play a complete match against geserver through a UDP proxy that sits BELOW
ENet, so ACKs and retransmissions are impaired too. --latency-ms is the
round-trip base latency (half each way); jitter, loss and reordering apply to
every datagram independently.

The run fails unless:
  * the match finishes and every client sees it finish;
  * every client reports zero prediction errors (an authoritative owner state
    that differed from its prediction with no server override);
  * the server matches all ten clients' last decoded worlds (convergence);
  * the server's tick stays under --max-tick-ms (p99.9 and max are both
    recorded; the gate uses the max);
  * every client's average downstream, measured on the wire including
    IPv4/UDP framing and ENet retransmissions, stays under --max-kbps.

On one machine the ten clients and the proxy compete with the server for CPU,
which a deployment (players on their own machines) does not. --server-cpus and
--load-cpus (Linux) place the server and the load on disjoint CPUs; the report
records the placement, and the default is no placement.
"""
import argparse
import heapq
import json
import os
from pathlib import Path
import random
import secrets
import selectors
import socket
import subprocess
import tempfile
import time


def rss_kib(pid):
    status = Path(f'/proc/{pid}/status')
    if status.exists():
        for line in status.read_text().splitlines():
            if line.startswith('VmRSS:'):
                return int(line.split()[1])
    return 0


def cpu_list(text):
    """'0' or '1-3,5-7' -> a set of CPU ids."""
    cpus = set()
    for part in filter(None, (text or '').split(',')):
        low, _, high = part.partition('-')
        cpus.update(range(int(low), int(high or low)+1))
    return cpus


def placed(cpus):
    """A preexec_fn pinning a child to cpus (or None when unset)."""
    if not cpus:
        return None
    return lambda: os.sched_setaffinity(0, cpus)


def run(args):
    rng = random.Random(args.seed)
    build = Path(args.build).resolve()
    server_exe = build/'games/capstone_fps/geserver'
    # A different client build (another compiler) checks that prediction is
    # exact between endpoints that were compiled differently.
    client_exe = Path(args.client_build or args.build).resolve()/'games/capstone_fps/geclients'
    seed = secrets.token_hex(32)
    env = dict(os.environ, GE_SERVER_KEY=seed)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as reserve:
        reserve.bind(('127.0.0.1', 0))
        server_port = reserve.getsockname()[1]
    selector = selectors.DefaultSelector()
    listener = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    listener.bind(('127.0.0.1', 0))
    listener.setblocking(False)
    selector.register(listener, selectors.EVENT_READ, None)
    upstreams, downstream_bytes, pending = {}, {}, []
    serial = dropped = 0
    rss_samples = []
    server_cpus, load_cpus = cpu_list(args.server_cpus), cpu_list(args.load_cpus)
    if server_cpus & load_cpus:
        raise RuntimeError('--server-cpus and --load-cpus overlap')
    if load_cpus:
        os.sched_setaffinity(0, load_cpus)  # the proxy is load too
    started = time.monotonic()
    with tempfile.TemporaryDirectory(prefix='ge-match-') as temp:
        accounts = Path(temp)/'accounts.txt'
        accounts.write_text(''.join(f'{i} {secrets.token_hex(32)}\n' for i in range(1, 11)))
        server_log, client_log = Path(temp)/'server.log', Path(temp)/'clients.log'
        server = clients = None
        with server_log.open('w') as server_out, client_log.open('w') as client_out:
            command = [str(server_exe), '--accounts', str(accounts), '--port', str(server_port),
                       '--tick-rate', str(args.tick_rate), '--players', '10',
                       '--rounds', str(args.rounds), '--round-seconds', str(args.round_seconds),
                       '--buy-seconds', str(args.buy_seconds), '--exit-after-match']
            if args.record:
                command += ['--record', str(Path(args.record).resolve())]
            server = subprocess.Popen(command, env=env, stdin=subprocess.PIPE,
                                      stdout=server_out, stderr=subprocess.STDOUT,
                                      preexec_fn=placed(server_cpus))
            try:
                deadline = time.monotonic()+20
                identity = None
                while identity is None:
                    text = server_log.read_text()
                    for line in text.splitlines():
                        if line.startswith('listening ') and 'identity=' in line:
                            identity = line.split('identity=')[1].strip()
                    if server.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError('server failed to start: '+text)
                    time.sleep(.01)
                clients = subprocess.Popen(
                    [str(client_exe), '--accounts', str(accounts), '--count', '10',
                     '--port', str(listener.getsockname()[1]), '--timeout', str(args.timeout),
                     '--server-key', identity],
                    env=env, stdout=client_out, stderr=subprocess.STDOUT,
                    preexec_fn=placed(load_cpus))
                next_sample = 0
                while clients.poll() is None or server.poll() is None:
                    now = time.monotonic()
                    if now-started > args.timeout+30:
                        raise RuntimeError('network match timed out')
                    if now >= next_sample:
                        rss_samples.append([round(now-started, 2), rss_kib(server.pid)])
                        next_sample = now+1
                    for event, _ in selector.select(.001):
                        sock = event.fileobj
                        data, address = sock.recvfrom(65536)
                        if event.data is None:
                            if address not in upstreams:
                                if len(upstreams) >= 10:
                                    raise RuntimeError('unexpected extra client')
                                upstream = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                                upstream.bind(('127.0.0.1', 0))
                                upstream.setblocking(False)
                                upstreams[address] = upstream
                                selector.register(upstream, selectors.EVENT_READ, address)
                            target, destination = upstreams[address], ('127.0.0.1', server_port)
                        else:
                            downstream_bytes[event.data] = downstream_bytes.get(event.data, 0)+len(data)+28
                            target, destination = listener, event.data
                        if rng.random() < args.loss:
                            dropped += 1
                            continue
                        delay = max(0, args.latency_ms/2000+rng.uniform(-args.jitter_ms, args.jitter_ms)/1000)
                        if rng.random() < args.reorder:
                            delay += args.latency_ms/1000
                        serial += 1
                        if len(pending) > 65536:
                            raise RuntimeError('proxy queue overflow')
                        heapq.heappush(pending, (now+delay, serial, target, destination, data))
                    while pending and pending[0][0] <= time.monotonic():
                        _, _, target, destination, data = heapq.heappop(pending)
                        target.sendto(data, destination)
                # geclients exits 3 when it ran but a client saw a prediction
                # error or a convergence mismatch: report it as a gate failure.
                if server.returncode or clients.returncode not in (0, 3):
                    raise RuntimeError(f'child failure: server={server.returncode}, '
                                       f'clients={clients.returncode}: '+client_log.read_text()[-2000:])
            finally:
                for child in (clients, server):
                    if child and child.poll() is None:
                        child.terminate()
                        try:
                            child.wait(timeout=3)
                        except subprocess.TimeoutExpired:
                            child.kill()
                            child.wait()
                selector.close()
                listener.close()
                for sock in upstreams.values():
                    sock.close()
                if args.logs:
                    Path(args.logs).mkdir(parents=True, exist_ok=True)
                    (Path(args.logs)/'server.log').write_text(server_log.read_text())
                    (Path(args.logs)/'clients.log').write_text(client_log.read_text())
        server_json = [json.loads(l) for l in server_log.read_text().splitlines() if l.startswith('{')]
        client_json = [json.loads(l) for l in client_log.read_text().splitlines() if l.startswith('{')]
    stats = next(x['server'] for x in server_json if 'server' in x)
    per_client = [x['client'] for x in client_json if 'client' in x]
    summary = next(x for x in client_json if 'clients' in x)
    seconds = stats['ticks']/args.tick_rate
    per_client_kbps = [n*8/seconds/1000 for n in downstream_bytes.values()]
    errors = sum(c['prediction_errors'] for c in per_client)
    failures = []
    if not stats['finished']:
        failures.append('the match did not finish')
    if len(per_client) != 10 or not summary['all_reports_match']:
        failures.append('a client world did not converge with the server')
    if stats['reports_matched'] != 10 or stats['reports_mismatched'] != 0:
        failures.append('the server did not verify all ten client worlds')
    if errors != 0:
        failures.append(f'{errors} prediction errors')
    if stats['max_tick_ms'] >= args.max_tick_ms:
        failures.append(f"max tick {stats['max_tick_ms']:.3f} ms")
    if len(per_client_kbps) != 10 or max(per_client_kbps) >= args.max_kbps:
        failures.append(f'downstream {max(per_client_kbps, default=0):.2f} kbit/s')
    return dict(
        ok=not failures, failures=failures, clients=len(per_client), tick_rate=args.tick_rate,
        server_build=str(build), client_build=str(Path(args.client_build or args.build).resolve()),
        rounds_to_win=args.rounds, round_seconds=args.round_seconds,
        round_trip_ms=args.latency_ms, loss=args.loss, jitter_ms=args.jitter_ms,
        reorder=args.reorder, seed=args.seed, dropped_datagrams=dropped,
        server_cpus=sorted(server_cpus), load_cpus=sorted(load_cpus),
        match_seconds=round(seconds, 2), prediction_errors=errors,
        explained_corrections=sum(c['explained_corrections'] for c in per_client),
        max_tick_ms=stats['max_tick_ms'], p999_tick_ms=stats['p999_tick_ms'],
        p99_tick_ms=stats['p99_tick_ms'], mean_tick_ms=stats['mean_tick_ms'],
        downstream_kbit_per_second=round(sum(per_client_kbps)/max(len(per_client_kbps), 1), 3),
        max_client_downstream_kbit_per_second=round(max(per_client_kbps, default=0), 3),
        wire_downstream_bytes=sum(downstream_bytes.values()),
        server_peak_rss_kib=max((s[1] for s in rss_samples), default=0),
        rss_samples=rss_samples, wall_seconds=round(time.monotonic()-started, 3),
        server=stats, client_reports=per_client)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', default='build/headless')
    ap.add_argument('--client-build', help='take geclients from this build (cross-compiler check)')
    ap.add_argument('--latency-ms', type=float, default=100)
    ap.add_argument('--jitter-ms', type=float, default=10)
    ap.add_argument('--loss', type=float, default=.02)
    ap.add_argument('--reorder', type=float, default=.05)
    ap.add_argument('--seed', type=int, default=61)
    ap.add_argument('--tick-rate', type=int, choices=[64, 128], default=64)
    ap.add_argument('--rounds', type=int, default=5, help='rounds to win (5 is a full match)')
    ap.add_argument('--round-seconds', type=int, default=105)
    ap.add_argument('--buy-seconds', type=float, default=6)
    ap.add_argument('--timeout', type=int, default=1800)
    ap.add_argument('--max-tick-ms', type=float, default=2.0)
    ap.add_argument('--max-kbps', type=float, default=64.0)
    ap.add_argument('--record', help='demo prefix; the recording is replayed by gedemo afterwards')
    ap.add_argument('--server-cpus', help="pin geserver to these CPUs, e.g. '0' (Linux)")
    ap.add_argument('--load-cpus', help="pin geclients and the proxy to these CPUs, e.g. '1-3,5-7'")
    ap.add_argument('--json')
    ap.add_argument('--logs')
    args = ap.parse_args()
    if not 0 <= args.loss <= 1 or not 0 <= args.reorder <= 1 or min(args.latency_ms, args.jitter_ms) < 0:
        ap.error('invalid link conditions')
    try:
        result = run(args)
        if args.record:
            demo = f'{Path(args.record).resolve()}.0.gedemo'
            replay = subprocess.run([str(Path(args.build).resolve()/'games/capstone_fps/gedemo'), demo],
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            result['demo_replay'] = replay.stdout.strip()
            if replay.returncode != 0:
                result['ok'] = False
                result['failures'].append('demo replay failed')
    except Exception as error:
        result = dict(ok=False, error=str(error))
    if args.json:
        Path(args.json).write_text(json.dumps(result, indent=2)+'\n')
    print(json.dumps({k: v for k, v in result.items() if k not in ('rss_samples', 'client_reports', 'server')}))
    return 0 if result['ok'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
